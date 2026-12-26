# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbgrid command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbgrid")
# synthetic swath data writer built in the build's test/utilities (test/utilities/mbcube_synthetic.cc)
const SYNTHETIC = isempty(MB_BUILD_DIR) ? abspath("mbcube_synthetic" * MB_EXE) :
                  joinpath(MB_BUILD_DIR, "test", "utilities", "mbcube_synthetic" * MB_EXE)

# mbgrid and mbclean run mbinfo, mblist and mbcopy by name (mb_check_info.c):
# use the built programs, not an installed MB-System
ENV["PATH"] = join([abspath(dirname(CMD)), get(ENV, "PATH", "")], Sys.iswindows() ? ';' : ':')

const TAHOE = "tahoe_98_134.0.em1000.mb51"

# f() run in a scratch directory with a small swath file and its datalist
function with_tahoe(f)
	src = abspath(joinpath("testdata", "mb51", TAHOE))
	mktempdir() do tmp
		cp(src, joinpath(tmp, TAHOE))
		write(joinpath(tmp, "datalist.mb-1"), TAHOE * " 51\n")
		cd(f, tmp)
	end
end

# Reads an mbgrid -G1 ascii grid, returning the list of values.
function read_ascii_grid(path)
	lines = split(read(path, String), '\n')
	nx, ny = (parse(Int, v) for v in split(lines[3]))
	# a NaN is printed as "-nan(ind)" by the MSVC runtime and as "nan" or "-nan" elsewhere
	values = [occursin("nan", v) ? NaN : parse(Float64, v) for line in lines[5:end] for v in split(line)]
	@assert length(values) == nx * ny
	return values
end

# The lines of an ascii grid without the two header lines that name the user and the time
grid_text(path) = split(unixlines(read(path, String)), '\n')[3:end]

# The bounds and the cell spacing of an ascii grid
function ascii_grid_region(path)
	lines = split(read(path, String), '\n')
	nx, ny = (parse(Int, v) for v in split(lines[3]))
	bounds = [parse(Float64, v) for v in split(lines[4])]
	return bounds, [(bounds[2] - bounds[1]) / (nx - 1), (bounds[4] - bounds[3]) / (ny - 1)]
end

# Whether two grids have the same nodes and values that differ by at most delta
same_values(a, b, delta) = length(a) == length(b) && all(abs(v - w) <= delta for (v, w) in zip(a, b))

# The bounds "west/east/south/north" (WGS84, degrees) in NAD27 (EPSG:4267), or nothing if they cannot
# be had. `reference` holds them as calculated with the best transformation, which needs grid files
# of PROJ that many installations lack; `output`, of a run with that projection, then names the missing
# files, and the bounds come from the installed cs2cs, which lacks the same files.
function nad27_bounds(bounds, reference, output)
	occursin("The PROJ library lacks", output) || return reference
	Sys.which("cs2cs") === nothing && return nothing
	w, e, s, n = split(bounds, '/')
	corners = map(((s, w), (n, e))) do (lat, lon)
		text = read(pipeline(`cs2cs -f %.10f EPSG:4326 EPSG:4267`; stdin = IOBuffer("$lat $lon\n")), String)
		return split(text)[1:2]
	end
	return join([corners[1][2], corners[2][2], corners[1][1], corners[2][1]], '/')
end

# Absolute errors of the grid nodes that have data, and the node count.
function depth_errors(path, truth)
	values = read_ascii_grid(path)
	errors = sort([abs(v - truth) for v in values if v < 99990.0])
	return errors, length(values)
end

# 99th percentile of the sorted node errors, indexed as Python's errors[int(0.99 * len(errors))]
p99(errors) = errors[floor(Int, 0.99 * length(errors)) + 1]

# Writes synthetic swath data and grids it as -G1 ascii grids.
function run_cube(tmp, seafloor, depth, sensordepth, root, options)
	swath = joinpath(tmp, root * ".mb71")
	datalist = joinpath(tmp, root * "_datalist.mb-1")
	mbcheck([SYNTHETIC, swath, seafloor, string(depth), string(sensordepth)])
	write(datalist, swath * " 71\n")
	cmd = vcat([abspath(CMD), "-I" * datalist, "-O" * joinpath(tmp, root), "-A1", "-G1"], options)
	output = cd(() -> mbcheck(cmd; stderr_to_stdout = true), tmp)
	println("\nOutput from ", join(cmd, ' '), ":\n--------------------------")
	println(output)
	return unixlines(output)
end

const BOUNDS = ["-R-124.51/-124.49/40.79/40.81", "-E10/10/meters"]

@testset "mbgrid" begin
	@testset "NoArgs" begin
		output = mbcheck([CMD]; stderr_to_stdout = true)
		@test occursin("Unable to open data list file:", output)
		@test occursin("datalist.mb-1", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("used to grid bathymetry, amplitude", output)
		@test occursin("curvature algorithm", output)
		@test occursin("usage:", output)
		@test occursin("-Xextend", output)
		@test occursin("CUBE", output)
		@test occursin("--cube-order=exclusive|special|1a|1b|2", output)
		@test occursin("--cube-depth-reference=sonar|surface", output)
		@test occursin("--cube-model-c=fraction", output)
		@test occursin("--cube-prediction=median[/factor]|gridfile", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("used to grid bathymetry, amplitude", output)
		@test occursin("curvature algorithm", output)
		@test occursin("usage:", output)
		@test occursin("-Xextend", output)
		@test occursin("dbg2", output)
		@test occursin("lonflip", output)
		@test occursin("minormax_weighted_mean_threshold:", output)
	end

	@testset "CubeInvalidOption" begin
		output, code = mbrun([CMD, "-F9", "--cube-order=4"]; stderr_to_stdout = true)
		@test code != 0
		@test occursin("Invalid CUBE option: --cube-order=4", output)
	end

	@testset "CubeOrderOfOtherEdition" begin
		# Order 3 exists only in edition 4 (and the CCOM table), Order 1a only in editions 5 and 6,
		# Exclusive Order only in edition 6
		for (options, message) in ((["--cube-order=3"], "IHO S-44 edition 6 has no order 3"),
		                           (["--cube-iho-edition=4", "--cube-order=1a"], "IHO S-44 edition 4 has no order 1a"),
		                           (["--cube-iho-edition=5", "--cube-order=exclusive"], "IHO S-44 edition 5 has no order exclusive"),
		                           (["--cube-iho-ccom", "--cube-order=1b"], "errmod_iho table (--cube-iho-ccom) has no order 1b"),
		                           (["--cube-iho-ccom", "--cube-iho-edition=4"], "cannot be combined"),
		                           (["--cube-iho-edition=3"], "Invalid CUBE option: --cube-iho-edition=3"))
			output, code = mbrun(vcat([CMD, "-F9"], options, BOUNDS); stderr_to_stdout = true)
			@test code != 0
			@test occursin(message, output)
		end
	end

	@testset "CubeIhoEdition" begin
		# the selected edition and order are reported before the data are read (run in a scratch
		# directory: mbgrid writes the list of the files used, grid.mb-1, in the current directory)
		cases = ((["--cube-iho-edition=4", "--cube-order=3"],
		          "IHO S-44 Ed. 4 Order 3 (TVU a 1.000 m, b 0.0230; THU 150.0 m + 5% of depth)"),
		         (["--cube-iho-edition=5", "--cube-order=2"],
		          "IHO S-44 Ed. 5 Order 2 (TVU a 1.000 m, b 0.0230; THU 20.0 m + 10% of depth)"),
		         (["--cube-order=2", "--cube-iho-edition=4"],
		          "IHO S-44 Ed. 4 Order 2 (TVU a 1.000 m, b 0.0230; THU 20.0 m + 5% of depth)"),
		         (["--cube-iho-ccom", "--cube-order=special"],
		          "CCOM errmod_iho Special Order (TVU a 0.200 m, b 0.0075; THU 2.0 m + 0% of depth)"))
		mktempdir() do tmp
			cd(tmp) do
				for (options, message) in cases
					output, _ = mbrun(vcat([abspath(CMD), "-F9"], options, BOUNDS); stderr_to_stdout = true)
					@test occursin("Sounding uncertainty:   " * message, output)
				end
			end
		end
	end

	@testset "ClipWideGrid" begin
		# mb_zgrid tested whether a sounding lies inside the grid with an int product that overflows on
		# grids more than 92680 cells wide or tall: on this 100000 x 5 cell grid it dropped the
		# soundings in columns 31224 to 68777, and -C interpolated no cell near them
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155",
		       "--dimensions=100000/5", "--output-format=1"]
		with_tahoe() do
			mbcheck(vcat(cmd, "--output=data"); stderr_to_stdout = true)
			mbcheck(vcat(cmd, ["--clip=200/2", "--output=clip"]); stderr_to_stdout = true)
			# the grids are stored column by column, 5 cells per column: columns 32000 to 67999
			middle = 32000*5+1:68000*5
			ndata = count(<(99990.0), read_ascii_grid("data.asc")[middle])
			nset = count(<(99990.0), read_ascii_grid("clip.asc")[middle])
			@test ndata > 10
			@test nset > 100 * ndata
		end
	end

	@testset "GridDimensions" begin
		# a grid needs at least 2 x 2 cells and at most as many cells as an int can index; other grids
		# are refused with status 12 (MB_ERROR_BAD_PARAMETER) before the grid arrays are allocated
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155",
		       "--output-format=1"]
		with_tahoe() do
			# a cell size in degrees given without units is in meters: 6e-05 m cells, about 1.9 million x
			# 3 million of them; counts like this or 65536 x 65537 overflowed an int, and mbgrid crashed
			# or could not allocate its arrays; 1 x 1 cells made a grid with an infinite cell size
			for option in ("--spacing=0.00006/0.00006", "--dimensions=65536/65537", "--dimensions=1/1")
				output, code = mbrun(vcat(cmd, [option, "--output=refused"]); stderr_to_stdout = true)
				@test code == 12
				@test occursin("Grid dimensions not usable", output)
				startswith(option, "--spacing") && @test occursin("-E values without units are in meters", output)
			end
			@test !isfile("refused.asc")

			# with its units the same cell size makes a 23 x 28 grid from the data
			mbcheck(vcat(cmd, ["--spacing=0.00006/0.00006/degrees", "--output=degrees"]); stderr_to_stdout = true)
			values = read_ascii_grid("degrees.asc")
			@test length(values) == 23 * 28
			@test count(<(99990.0), values) > 20
		end
	end

	@testset "FootprintGriddingOutputInSubfolder" begin
		# the second pass of -F5, -F7 and -F8 must read the input datalist, not the output datalist,
		# whose relative entries do not resolve from its folder
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			cmd = abspath(CMD)
			mktempdir() do tmp
				cd(tmp) do
					mbcheck([SYNTHETIC, joinpath(tmp, "flat.mb71"), "flat", "100", "0"])
					write("datalist.mb-1", "flat.mb71 71\n")
					mkdir("grids")
					for algorithm in ("5", "7", "8")
						output = unixlines(mbcheck([cmd, "-Idatalist.mb-1", "-Ogrids/flat" * algorithm, "-A1", "-G1",
						                            "-F" * algorithm, "-E4/4/meters"]; stderr_to_stdout = true))
						@test !occursin("\n0 total data points processed", output)
						values = read_ascii_grid(joinpath("grids", "flat" * algorithm * ".asc"))
						@test count(<(99990.0), values) > 0.5 * length(values)
					end
				end
			end
		end
	end

	@testset "CubeRejectsAmplitude" begin
		output, code = mbrun(vcat([CMD, "-F9", "-A3"], BOUNDS); stderr_to_stdout = true)
		@test code != 0
		@test occursin("only available for bathymetry and topography", output)
	end

	@testset "CubeRejectsTimeDifference" begin
		output, code = mbrun(vcat([CMD, "-F9", "-U10"], BOUNDS); stderr_to_stdout = true)
		@test code != 0
		@test occursin("cannot be used with CUBE gridding", output)
	end

	@testset "CubeFlatSeafloor" begin
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mktempdir() do tmp
				output = run_cube(tmp, "flat", 100, 0, "flat", ["-F9", "-E2/2/meters", "-M"])
				@test occursin("CUBE (Combined Uncertainty and Bathymetric Estimator)", output)
				@test occursin("Sounding uncertainty:   IHO S-44 Ed. 6 Order 2", output)
				errors, nnodes = depth_errors(joinpath(tmp, "flat.asc"), 100.0)
				@test length(errors) > 0.85 * nnodes
				@test errors[end] < 0.25
				for suffix in ("_num", "_sd", "_nhyp", "_strength")
					@test isfile(joinpath(tmp, "flat" * suffix * ".asc"))
				end
				nhyp = read_ascii_grid(joinpath(tmp, "flat_nhyp.asc"))
				strength = read_ascii_grid(joinpath(tmp, "flat_strength.asc"))
				depth = read_ascii_grid(joinpath(tmp, "flat.asc"))
				used = [k for (k, z) in enumerate(depth) if z < 99990.0]
				@test all(nhyp[k] >= 1.0 for k in used)
				@test all(0.0 <= strength[k] <= 5.0 for k in used)
			end
		end
	end

	@testset "CubeRejectsSpikes" begin
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mktempdir() do tmp
				run_cube(tmp, "spikes", 100, 0, "cube", ["-F9", "-E2/2/meters"])
				run_cube(tmp, "spikes", 100, 0, "median", ["-F2", "-E2/2/meters"])
				cube_errors, _ = depth_errors(joinpath(tmp, "cube.asc"), 100.0)
				median_errors, _ = depth_errors(joinpath(tmp, "median.asc"), 100.0)
				# 99th percentile of the node errors
				@test p99(cube_errors) < 0.3
				@test p99(median_errors) > 1.0
			end
		end
	end

	@testset "CubePredictedRuleNeedsPrediction" begin
		output, code = mbrun(vcat([CMD, "-F9", "--cube-extractor=predicted"], BOUNDS); stderr_to_stdout = true)
		@test code != 0
		@test occursin("needs a predicted surface", output)
	end

	@testset "CubeMedianPrediction" begin
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mktempdir() do tmp
				# sparse data (a few soundings per 2 m node): the median is taken on a grid four times
				# coarser, so single spikes do not become predictions
				output = run_cube(tmp, "spikes", 100, 0, "pred",
				                  ["-F9", "-E2/2/meters", "--cube-prediction=median/4", "--cube-extractor=predicted"])
				@test occursin("Predicted surface:      median of the soundings nearest to each node", output)
				@test occursin("4 times the node spacing", output)
				@test occursin("data points used for the median predicted surface", output)
				@test occursin("Predicted surface set at", output)
				errors, _ = depth_errors(joinpath(tmp, "pred.asc"), 100.0)
				@test p99(errors) < 0.3
			end
		end
	end

	@testset "CubeGridTitle" begin
		gmt = Sys.which("gmt")
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		elseif gmt === nothing
			@test_skip "gmt not found"
		else
			mktempdir() do tmp
				run_cube(tmp, "flat", 100, 0, "title", ["-F9", "-E4/4/meters", "-G3", "--cube-iho-edition=5",
				                                        "--cube-order=1a"])
				info = mbcheck([gmt, "grdinfo", joinpath(tmp, "title.grd")])
				@test occursin("Bathymetry Grid (CUBE, IHO S-44 Ed. 5 Order 1a)", info)
			end
		end
	end

	@testset "CubeDepthBelowSonar" begin
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mktempdir() do tmp
				# AUV 50 m above a 3000 m seafloor with spikes: uncertainties scaled by the depth below
				# the sonar reject the spikes, uncertainties scaled by the full water depth let them bias
				# the surface
				options = ["-F9", "-E4/4/meters", "--cube-order=special"]
				run_cube(tmp, "spikes", 3000, 2950, "sonar", options)
				run_cube(tmp, "spikes", 3000, 2950, "surface", vcat(options, ["--cube-depth-reference=surface"]))
				sonar_errors, _ = depth_errors(joinpath(tmp, "sonar.asc"), 3000.0)
				surface_errors, _ = depth_errors(joinpath(tmp, "surface.asc"), 3000.0)
				@test sonar_errors[end] < 0.3
				@test surface_errors[end] > 1.0
			end
		end
	end

	@testset "CubePredictionGridSign" begin
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mktempdir() do tmp
				# a grid of heights (-A2) is the predicted surface of a topography grid, but not of a
				# bathymetry grid (-A1)
				swath = joinpath(tmp, "flat.mb71")
				datalist = joinpath(tmp, "flat_datalist.mb-1")
				mbcheck([SYNTHETIC, swath, "flat", "100", "0"])
				write(datalist, swath * " 71\n")
				cmd = [abspath(CMD), "-I" * datalist]
				cd(tmp) do
					mbcheck(vcat(cmd, ["-O" * joinpath(tmp, "height"), "-A2", "-F2", "-E4/4/meters"]);
					        stderr_to_stdout = true)
					cube = vcat(cmd, ["-F9", "-E2/2/meters", "-G1", "--cube-prediction=" * joinpath(tmp, "height.grd")])
					output, code = mbrun(vcat(cube, ["-A1", "-O" * joinpath(tmp, "bathymetry")]); stderr_to_stdout = true)
					@test code == 12	# MB_ERROR_BAD_PARAMETER
					@test occursin("with -A1 its values must be depths (positive down)", output)
					output, code = mbrun(vcat(cube, ["-A2", "-O" * joinpath(tmp, "topography")]); stderr_to_stdout = true)
					@test code == 0
					@test occursin("Predicted surface set at", output)
				end
			end
		end
	end

	@testset "BackgroundGridSize" begin
		# with a background (-K) the background points are held in arrays first allocated for twice as
		# many points as grid cells, which must not be more points than the spline interpolation takes;
		# larger grids are refused with status 12 before the background is read (with 19000 x 19000 cells
		# mbgrid could not allocate the arrays, and above about 716 million cells their size wrapped around)
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155"]
		with_tahoe() do
			mbcheck(vcat(cmd, ["--dimensions=20/20", "--output=background"]); stderr_to_stdout = true)
			@test isfile("background.grd")
			output, code = mbrun(vcat(cmd, ["--dimensions=19000/19000", "--background-data=background.grd",
			                                "--output-format=1", "--output=refused"]); stderr_to_stdout = true)
			@test code == 12
			@test occursin("Grid dimensions too large for a background (-K)", output)
			@test occursin("at most 357913940 cells", output)
			@test !occursin("Extracting background", output)
		end
	end

	@testset "Background" begin
		# a background grid (-K) fills the cells without data and leaves the others as they are; mbgrid
		# reads it with GMT programs and deletes its temporary grids with rm
		if Sys.which("gmt") === nothing || Sys.which("rm") === nothing
			@test_skip "gmt or rm not found"
		else
			cmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155"]
			with_tahoe() do
				mbcheck(vcat(cmd, ["--dimensions=20/20", "--output=background"]); stderr_to_stdout = true)
				grid = vcat(cmd, ["--spacing=0.00006/0.00006/degrees", "--output-format=1"])
				mbcheck(vcat(grid, "--output=plain"); stderr_to_stdout = true)
				output = mbcheck(vcat(grid, ["--background-data=background.grd", "--output=filled"]); stderr_to_stdout = true)
				@test occursin("background points", output)
				plain = read_ascii_grid("plain.asc")
				filled = read_ascii_grid("filled.asc")
				@test length(filled) == 23 * 28
				@test all(<(99990.0), filled)
				data = [(p, f) for (p, f) in zip(plain, filled) if p < 99990.0]
				@test length(data) > 20
				@test all(p == f for (p, f) in data)
			end
		end
	end

	@testset "SplineInterpolation" begin
		# spline interpolation (-C) takes every cell set from the data as a point, fills empty cells within
		# clip cells of the data (mode 2) and leaves the cells set from the data as they are
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155",
		       "--spacing=0.00006/0.00006/degrees", "--output-format=1"]
		with_tahoe() do
			mbcheck(vcat(cmd, "--output=plain"); stderr_to_stdout = true)
			output = mbcheck(vcat(cmd, ["--clip=3/2", "--output=clip"]); stderr_to_stdout = true)
			plain = read_ascii_grid("plain.asc")
			clip = read_ascii_grid("clip.asc")
			nset = count(<(99990.0), plain)
			@test nset > 20
			@test occursin("spline interpolation with $nset data points", output)
			@test length(clip) == length(plain)
			@test count(<(99990.0), clip) > 2 * nset
			@test all(p == c for (p, c) in zip(plain, clip) if p < 99990.0)
		end
	end

	@testset "SpacingUnits" begin
		# -E takes one value for both directions, the units after either value (also without a slash) and
		# the unit names in any case; a projected grid (-J) converts every unit to meters. mbgrid used to
		# ignore -E with one value, read the units by their first letter ("minutes" as meters, "ARCSEC" as
		# degrees) and use the values of a projected grid as meters whatever their units
		unitcmd = [abspath(CMD), "--input=datalist.mb-1", "--bounds=-120.0121/-120.0108/39.2139/39.2155", "--output-format=1"]
		with_tahoe() do
			function grid(options...)
				output = unixlines(mbcheck(vcat(unitcmd, collect(String, options), "--output=grid"); stderr_to_stdout = true))
				return grid_text("grid.asc"), output
			end

			# geographic grids
			meters, _ = grid("--spacing=10/10/meters")
			@test split(meters[1]) == ["12", "19"]
			for spacing in ("10", "10/m", "10m", "10/10m", "0.01/0.01/KM", "0.01/0.01km", "10/10/Metres")
				@test grid("--spacing=" * spacing)[1] == meters
			end
			arcsec, _ = grid("--spacing=0.3/0.3/arcsec")
			@test arcsec[1] != meters[1]
			for spacing in ("0.3/arcsec", "0.3/0.3/ARCSEC", "0.3/0.3/sec", "0.005/0.005/minutes")
				@test grid("--spacing=" * spacing)[1] == arcsec
			end

			# an unknown word is read as before, by its first letter, with a warning
			unknown, output = grid("--spacing=10/10/metric")
			@test unknown == meters
			@test occursin("units \"metric\" (-E) are not known; read as meters", output)

			# projected grids: every unit is converted to meters, angles at the central latitude; 0.36
			# arcsec are about 8.6 m east-west and 11.1 m north-south
			meters, _ = grid("--projection=UTM10N", "--spacing=10/10/meters")
			for spacing in ("10", "0.01/0.01/km", "0.01/km", "0.01/0.01km", "32.808398950131235/32.808398950131235/feet")
				@test grid("--projection=UTM10N", "--spacing=" * spacing)[1] == meters
			end
			_, output = grid("--projection=UTM10N", "--spacing=0.36/0.36/arcsec")
			spacing = [split(line) for line in split(output, '\n') if startswith(line, "Specified E") || startswith(line, "Specified N")]
			@test [s[end] for s in spacing] == ["meters", "meters"]
			@test abs(parse(Float64, spacing[1][end-1]) - 8.6) <= 0.1
			@test abs(parse(Float64, spacing[2][end-1]) - 11.1) <= 0.1

			# an argument that cannot be read stops the program (it used to be ignored)
			for option in ("--spacing=abc", "--spacing=10m/20m")
				output, code = mbrun(vcat(unitcmd, [option, "--output=refused"]); stderr_to_stdout = true)
				@test code == 9
				@test occursin("Invalid grid spacing option: " * option, output)
			end
		end
	end

	@testset "ProjectionInFeet" begin
		# a projection in feet (EPSG:2226, California zone 2 in US survey feet) gives the grids of the same
		# projection in meters (EPSG:26942) with the bounds and the cell spacing in feet. mbgrid used to
		# take the feet as meters: -E1/1/meters made cells of 1 foot, and the footprint (-F5, -F6) and CUBE
		# (-F9) algorithms mixed feet with depths in meters
		foot = 1200.0 / 3937.0
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--output-format=1"]
		lonlat = "--bounds=-120.0119/-120.0110/39.2140/39.2154"
		with_tahoe() do
			# the bounds, cell spacing and values of the grid
			function grid(epsg, options...)
				output = mbcheck(vcat(cmd, ["--projection=EPSG:" * epsg, "--output=grid"], collect(String, options));
				                 stderr_to_stdout = true)
				return ascii_grid_region("grid.asc")..., read_ascii_grid("grid.asc"), output
			end

			for options in (["--algorithm=1"], ["--algorithm=2"], ["--algorithm=5"], ["--algorithm=6"], ["--algorithm=9"],
			                ["--algorithm=1", "--shift=10/20"], ["--algorithm=1", "--shift=10/20/2"])
				bounds, spacing, meters, _ = grid("26942", lonlat, "--spacing=1/1/meters!", options...)
				bounds_ft, spacing_ft, feet, output = grid("2226", lonlat, "--spacing=1/1/meters!", options...)
				@test occursin("Projection units: US survey feet", output)
				@test same_values(bounds_ft .* foot, bounds, 0.001)
				@test same_values(spacing, [1.0, 1.0], 0.0001)
				@test same_values(spacing_ft, [1.0, 1.0] ./ foot, 0.0001)
				@test count(<(99990.0), meters) > 40
				@test same_values(meters, feet, 0.02)
			end

			# feet are the feet of the projection; values without units are meters
			_, spacing, _, _ = grid("2226", lonlat, "--spacing=3/3/feet!")
			@test abs(spacing[1] - 3.0) <= 1.0e-6
			_, spacing, _, _ = grid("2226", lonlat, "--spacing=2!")
			@test abs(spacing[1] - 2.0 / foot) <= 0.0001

			# bounds as eastings and northings are in the units of the projection
			bounds, _, _, _ = grid("2226", "--bounds=7124892/7125158/2210101/2210617", "--spacing=1/1/meters")
			@test same_values(bounds, [7124892.0, 7125158.0, 2210101.0, 2210617.0], 0.001)

			# LTM in lower case is the same projection; with an origin it used to be refused
			local_bounds, _, _, _ = grid("2226", lonlat, "--spacing=1", "--projection=LTM-120.01/39.21")
			lower, _, _, _ = grid("2226", lonlat, "--spacing=1", "--projection=ltm-120.01/39.21")
			@test lower == local_bounds
			@test abs(lower[1]) < 1000.0

			# WGS84 given with -J is the same as no -J
			mbcheck(vcat(cmd, [lonlat, "--spacing=1", "--output=geographic"]); stderr_to_stdout = true)
			grid("4326", lonlat, "--spacing=1")
			@test grid_text("grid.asc") == grid_text("geographic.asc")
		end
	end

	@testset "GeographicDatum" begin
		# a geographic coordinate system in another datum (EPSG:4267, NAD27): the bounds are in that datum,
		# and the grid has the values of the WGS84 grid of the same area. The shift was calculated with
		# cs2cs from PROJ: 89 m east and 10 m north
		cmd = [abspath(CMD), "--input=datalist.mb-1", "--spacing=1"]
		wgs84 = ["--bounds=-120.0119/-120.0110/39.2140/39.2154"]
		wide = ["--bounds=-120.016/-120.007/39.211/39.219", "--spacing=5", "--clip=20", "--algorithm=1"]
		with_tahoe() do
			function grid(options)
				output = mbcheck(vcat(cmd, options, ["--output-format=1", "--output=grid"]); stderr_to_stdout = true)
				return read_ascii_grid("grid.asc"), output
			end
			# without -R the bounds are those of the data, converted to the datum
			_, output = grid(["--algorithm=1", "--projection=EPSG:4267"])
			@test parse(Int, match(r"Bins set using data: +(\d+)", output)[1]) > 40

			small = nad27_bounds("-120.0119/-120.0110/39.2140/39.2154",
			                     "-120.0108694135/-120.0099693971/39.2140881540/39.2154881571", output)
			large = nad27_bounds("-120.016/-120.007/39.211/39.219", "-120.0149694/-120.0059693/39.2110881/39.2190881", output)
			function compare(options, options27, delta)
				values, _ = grid(vcat(wgs84, options))
				values27, output27 = grid(vcat(["--bounds=" * small, "--projection=EPSG:4267"], options27))
				@test occursin("Grid projection: EPSG:4267", output27)
				@test count(<(99990.0), values) > 40
				@test same_values(values, values27, delta)
			end

			if small === nothing || large === nothing
				@test_skip "PROJ lacks grid files and cs2cs was not found"
			else
				for algorithm in ("1", "2", "6", "9")
					compare(["--algorithm=" * algorithm], ["--algorithm=" * algorithm], 0.01)
				end

				# a CUBE predicted surface in either datum
				wide27 = vcat(["--bounds=" * large, "--projection=EPSG:4267"], wide[2:end])
				for (root, options) in (("wide", wide), ("wide27", wide27))
					mbcheck(vcat(cmd, options, "--output=" * root); stderr_to_stdout = true)
				end
				cube(surface) = ["--algorithm=9", "--cube-extractor=predicted", "--cube-prediction=" * surface]
				compare(cube("wide.grd"), cube("wide27.grd"), 0.1)
				compare(cube("wide27.grd"), cube("wide.grd"), 0.1)
			end

			# an area outside the area of use of the datum is an error (EPSG:4230, European Datum 1950)
			output, code = mbrun(vcat(cmd, wgs84, ["--algorithm=1", "--projection=EPSG:4230", "--output=refused"]);
			                     stderr_to_stdout = true)
			@test code != 0
			@test occursin("not inside the area of use", output)
		end
	end

	@testset "ListOfFilesWithBlanks" begin
		# mbgrid lists the files that it used in a datalist named after the grid; with blanks in their
		# paths, gridding that datalist makes the same grid again
		options = ["--bounds=-120.0121/-120.0108/39.2139/39.2155", "--dimensions=23/28", "--output-format=1"]
		cmd = abspath(CMD)
		src = abspath(joinpath("testdata", "mb51", TAHOE))
		mktempdir() do tmp
			survey = joinpath(tmp, "lake survey")
			mkdir(survey)
			cp(src, joinpath(survey, "line 134.mb51"))
			write(joinpath(survey, "datalist.mb-1"), "line 134.mb51 51\n")
			cd(tmp) do
				for (datalist, root) in ((joinpath(survey, "datalist.mb-1"), "first"), ("first.mb-1", "second"))
					mbcheck(vcat([cmd, "--input=" * datalist, "--output=" * root], options); stderr_to_stdout = true)
				end
				first_grid = read_ascii_grid("first.asc")
				@test count(<(99990.0), first_grid) > 20
				@test first_grid == read_ascii_grid("second.asc")
			end
		end
	end
end
