# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbmosaic command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbmosaic")
# synthetic swath data writer built in the build's test/utilities (test/utilities/mbcube_synthetic.cc)
const SYNTHETIC = isempty(MB_BUILD_DIR) ? abspath("mbcube_synthetic" * MB_EXE) :
                  joinpath(MB_BUILD_DIR, "test", "utilities", "mbcube_synthetic" * MB_EXE)

# mbmosaic runs mbinfo and mblist by name (mb_check_info.c): use the built programs, not an
# installed MB-System
ENV["PATH"] = join([abspath(dirname(CMD)), get(ENV, "PATH", "")], Sys.iswindows() ? ';' : ':')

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

# The values and the header (lower case names) of an Arc ascii grid
function read_arc_grid(path)
	lines = split(unixlines(read(path, String)), '\n')
	header = Dict(lowercase(split(line)[1]) => String(split(line)[2]) for line in lines[1:6])
	return [parse(Float64, v) for line in lines[7:end] for v in split(line)], header
end

@testset "mbmosaic" begin
	@testset "NoArgs" begin
		output = mbcheck([CMD]; stderr_to_stdout = true)
		@test occursin("Unable to open data list file:", output)
		@test occursin("datalist.mb-1", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("utility used to mosaic amplitude", output)
		@test occursin("usage:", output)
		@test occursin("-Zbathdef", output)
		@test occursin("--average=db|linear {-Kdb|linear}", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("utility used to mosaic amplitude", output)
		@test occursin("usage:", output)
		@test occursin("-Zbathdef", output)
		@test occursin("dbg2", output)
		@test occursin("lonflip", output)
		@test occursin("topogridfile:", output)
		@test occursin("average_linear:", output)
	end

	base = [abspath(CMD), "--input=datalist.mb-1", "--data-type=3", "--priority-range=1",
	        "--bounds=-120.0121/-120.0108/39.2139/39.2155", "--grid-format=4"]
	cmd = vcat(base, "--grid-spacing=5/5/meters!")

	@testset "AverageLinear" begin
		# --average=linear gives each cell the mean of the linear intensities, in dB. With the same
		# weights that mean is never below the mean of the dB values, and it is above it wherever a
		# cell holds different values.
		with_tahoe() do
			function grid(root, options...)
				mbcheck(vcat(cmd, ["--output=" * root], collect(String, options)); stderr_to_stdout = true)
				values, header = read_arc_grid(root * ".asc")
				return values, parse(Float64, header["nodata_value"])
			end
			default, nodata = grid("default")
			db, _ = grid("db", "--average=db")
			linear, _ = grid("linear", "--average=linear")
			@test default == db
			@test length(db) == length(linear)
			cells = [(d, l) for (d, l) in zip(db, linear) if d != nodata && l != nodata]
			@test length(cells) > 20
			@test all(l >= d - 1e-3 for (d, l) in cells)
			@test count(l > d + 0.01 for (d, l) in cells) > length(cells) ÷ 2
		end
	end

	@testset "BackscatterInfo" begin
		# an amplitude mosaic is described in <grid file>.bsinfo: one section per contributing file
		# with its level state and parameter file settings
		with_tahoe() do
			mbcheck(vcat(cmd, "--output=plain"); stderr_to_stdout = true)
			text = read("plain.asc.bsinfo", String)
			for expected in ("data: beam amplitude", "averaging db", "file: " * TAHOE, "level state: 0x080 (unknown)",
			                 "parameter file: none", "processing level: unknown", "grid title: Amplitude Grid",
			                 "summary: 1 files")
				@test occursin(expected, text)
			end
			@test !occursin("MIXED", text)

			write(TAHOE * ".par", "AMPCORRMODE 1\nAMPCORRFILE missing.aga\nAMPCORRREFERENCE 20/60\n")
			mbcheck(vcat(cmd, ["--output=par", "--average=linear"]); stderr_to_stdout = true)
			text = read("par.asc.bsinfo", String)
			for expected in ("averaging linear", "AMPCORRMODE 1", "AMPCORRREFERENCE 20/60",
			                 "table averaging: table not found", "processing level: unknown, angle table applied")
				@test occursin(expected, text)
			end
		end
	end

	@testset "GridDimensions" begin
		# a grid needs at least 2 x 2 cells and at most as many cells as an int can index; other grids
		# are refused with status 12 (MB_ERROR_BAD_PARAMETER) before the grid arrays are allocated
		with_tahoe() do
			# a cell size in degrees given without units is in meters: 6e-05 m cells, about 1.9 million x
			# 3 million of them; counts like this or 65536 x 65537 overflowed an int, and mbmosaic crashed
			# or ended with status 0 and no grid; 1 x 1 cells made a grid with an infinite cell size
			for option in ("--grid-spacing=0.00006/0.00006", "--grid-dimensions=65536/65537", "--grid-dimensions=1/1")
				output, code = mbrun(vcat(base, [option, "--output=refused"]); stderr_to_stdout = true)
				@test code == 12
				@test occursin("Grid dimensions not usable", output)
				startswith(option, "--grid-spacing") && @test occursin("-E values without units are in meters", output)
			end
			@test !isfile("refused.asc")

			# with its units the same cell size makes a grid from the data
			mbcheck(vcat(base, ["--grid-spacing=0.00006/0.00006/degrees", "--output=degrees"]); stderr_to_stdout = true)
			values, header = read_arc_grid("degrees.asc")
			@test header["ncols"] == "23"
			@test header["nrows"] == "28"
			nodata = parse(Float64, header["nodata_value"])
			@test length(values) == 23 * 28
			@test count(!=(nodata), values) > 20
		end
	end

	@testset "BathymetryOnlyFile" begin
		# the beam angle, slope and priority arrays hold one value per bathymetry beam, also for a file
		# without amplitudes (format 71 from mbcube_synthetic)
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			program = abspath(CMD)
			mktempdir() do tmp
				cd(tmp) do
					mbcheck([SYNTHETIC, joinpath(tmp, "flat.mb71"), "flat", "100", "0"])
					write("datalist.mb-1", "flat.mb71 71\n")
					for datatype in ("3", "5", "6", "7"), average in (String[], ["--priority-range=1"])
						_, code = mbrun(vcat([program, "--input=datalist.mb-1", "--data-type=" * datatype,
						                      "--grid-spacing=5/5/meters!", "--grid-format=4", "--output=flat"], average);
						                stderr_to_stdout = true)
						@test code == 0
					end
				end
			end
		end
	end

	@testset "SlopeAverage" begin
		# grazing angle and slope mosaics with a priority range compute the bathymetry slopes again in the
		# second (averaging) pass
		with_tahoe() do
			for datatype in ("6", "7")
				_, code = mbrun([cmd[1], "--input=datalist.mb-1", "--data-type=" * datatype, "--priority-range=1",
				                 "--grid-spacing=5/5/meters!", "--bounds=-120.0121/-120.0108/39.2139/39.2155",
				                 "--grid-format=4", "--output=slope" * datatype]; stderr_to_stdout = true)
				@test code == 0
				values, header = read_arc_grid("slope" * datatype * ".asc")
				@test count(!=(parse(Float64, header["nodata_value"])), values) > 20
			end
		end
	end

	@testset "OutputDatalist" begin
		# the output datalist lists each contributing file once, with its prefix, also when it is written
		# in the second (averaging) pass
		with_tahoe() do
			for (root, average) in (("single", String[]), ("average", ["--priority-range=1"]))
				mbcheck(vcat([cmd[1], "--input=datalist.mb-1", "--data-type=3", "--grid-spacing=5/5/meters!",
				              "--bounds=-120.0121/-120.0108/39.2139/39.2155", "--grid-format=4", "--output=" * root], average);
				        stderr_to_stdout = true)
				entries = [split(line)[1:2] for line in eachline(root * ".mb-1") if !isempty(strip(line))]
				@test entries == [["R:" * TAHOE, "51"]]
			end
		end
	end

	@testset "SplineInterpolation" begin
		# spline interpolation (-C) takes every cell set from the data as a point, fills empty cells within
		# clip cells of the data (mode 2) and leaves the cells set from the data as they are
		with_tahoe() do
			spline = vcat(base, "--grid-spacing=0.00006/0.00006/degrees")
			mbcheck(vcat(spline, "--output=plain"); stderr_to_stdout = true)
			output = mbcheck(vcat(spline, ["--spline-interpolation=3/2", "--verbose", "--output=clip"]); stderr_to_stdout = true)
			plain, header = read_arc_grid("plain.asc")
			nodata = parse(Float64, header["nodata_value"])
			clip, _ = read_arc_grid("clip.asc")
			nset = count(!=(nodata), plain)
			@test nset > 20
			@test occursin("spline interpolation with $nset data points", output)
			@test length(clip) == length(plain)
			@test count(!=(nodata), clip) > 2 * nset
			@test all(p == c for (p, c) in zip(plain, clip) if p != nodata)
		end
	end

	@testset "SplineInterpolationNoValues" begin
		# spline interpolation (-C) uses only cells with values below 99999, the value that marks cells
		# without data; MB-System reads the amplitudes of the format 42 test file as infinite, so no cell
		# has such a value: mbmosaic then skips the interpolation and writes the grid it writes without -C
		# (it used to crash)
		swath = "TN136HS.309.snipped.mb42"
		src = abspath(joinpath("testdata", "mb42", swath))
		infinite = [abspath(CMD), "--input=datalist.mb-1", "--data-type=3", "--grid-format=4"]
		mktempdir() do tmp
			cp(src, joinpath(tmp, swath))
			cd(tmp) do
				write("datalist.mb-1", swath * " 42\n")
				mbcheck(vcat(infinite, "--output=plain"); stderr_to_stdout = true)
				plain, header = read_arc_grid("plain.asc")
				nodata = parse(Float64, header["nodata_value"])
				if count(!=(nodata), plain) == 0 || any(<(nodata), plain)
					@test_skip "the format 42 test file no longer gives only cells without a value below 99999"
				else
					output, code = mbrun(vcat(infinite, ["--spline-interpolation=3", "--output=clip"]); stderr_to_stdout = true)
					@test code == 0
					@test occursin("Spline interpolation (-C) skipped: no cell has a value below 99999", output)
					@test isequal(read_arc_grid("clip.asc")[1], plain)
				end
			end
		end
	end

	@testset "SpacingUnits" begin
		# -E takes one value for both directions, the units after either value (also without a slash) and
		# the unit names in any case; a projected grid (-J) converts every unit to meters. mbmosaic used to
		# ignore -E with one value, read the units by their first letter ("minutes" as meters, "ARCSEC" as
		# degrees) and use the values of a projected grid as meters whatever their units
		unitcmd = [abspath(CMD), "--input=datalist.mb-1", "--data-type=3", "--priority-range=1", "--bounds=-120.0121/-120.0108/39.2139/39.2155", "--grid-format=1"]
		with_tahoe() do
			function grid(options...)
				output = unixlines(mbcheck(vcat(unitcmd, collect(String, options), "--output=grid"); stderr_to_stdout = true))
				return grid_text("grid.asc"), output
			end

			# geographic grids
			meters, _ = grid("--grid-spacing=10/10/meters")
			@test split(meters[1]) == ["12", "19"]
			for spacing in ("10", "10/m", "10m", "10/10m", "0.01/0.01/KM", "0.01/0.01km", "10/10/Metres")
				@test grid("--grid-spacing=" * spacing)[1] == meters
			end
			arcsec, _ = grid("--grid-spacing=0.3/0.3/arcsec")
			@test arcsec[1] != meters[1]
			for spacing in ("0.3/arcsec", "0.3/0.3/ARCSEC", "0.3/0.3/sec", "0.005/0.005/minutes")
				@test grid("--grid-spacing=" * spacing)[1] == arcsec
			end

			# an unknown word is read as before, by its first letter, with a warning
			unknown, output = grid("--grid-spacing=10/10/metric")
			@test unknown == meters
			@test occursin("units \"metric\" (-E) are not known; read as meters", output)

			# projected grids: every unit is converted to meters, angles at the central latitude; 0.36
			# arcsec are about 8.6 m east-west and 11.1 m north-south
			meters, _ = grid("--projection=UTM10N", "--grid-spacing=10/10/meters")
			for spacing in ("10", "0.01/0.01/km", "0.01/km", "0.01/0.01km", "32.808398950131235/32.808398950131235/feet")
				@test grid("--projection=UTM10N", "--grid-spacing=" * spacing)[1] == meters
			end
			_, output = grid("--projection=UTM10N", "--grid-spacing=0.36/0.36/arcsec")
			spacing = [split(line) for line in split(output, '\n') if startswith(line, "Specified E") || startswith(line, "Specified N")]
			@test [s[end] for s in spacing] == ["meters", "meters"]
			@test abs(parse(Float64, spacing[1][end-1]) - 8.6) <= 0.1
			@test abs(parse(Float64, spacing[2][end-1]) - 11.1) <= 0.1

			# an argument that cannot be read stops the program (it used to be ignored)
			for option in ("--grid-spacing=abc", "--grid-spacing=10m/20m")
				output, code = mbrun(vcat(unitcmd, [option, "--output=refused"]); stderr_to_stdout = true)
				@test code == 9
				@test occursin("Invalid grid spacing option: " * option, output)
			end
		end
	end

	@testset "ProjectionInFeet" begin
		# a projection in feet (EPSG:2226, California zone 2 in US survey feet) gives the mosaics of the
		# same projection in meters (EPSG:26942) with the bounds and the cell spacing in feet; mbmosaic
		# used to take the feet as meters, so that -E1/1/meters made cells of 1 foot
		foot = 1200.0 / 3937.0
		program = [abspath(CMD), "--input=datalist.mb-1", "--grid-format=1"]
		lonlat = "--bounds=-120.0119/-120.0110/39.2140/39.2154"
		with_tahoe() do
			# the bounds, cell spacing and values of the mosaic
			function mosaic(epsg, options...)
				output = mbcheck(vcat(program, ["--projection=EPSG:" * epsg, "--output=grid"], collect(String, options));
				                 stderr_to_stdout = true)
				return ascii_grid_region("grid.asc")...,
				       [parse(Float64, v) for line in grid_text("grid.asc")[3:end] for v in split(line)], output
			end

			for datatype in ("3", "4")
				options = (lonlat, "--data-type=" * datatype, "--grid-spacing=1/1/meters!")
				bounds, spacing, meters, _ = mosaic("26942", options...)
				bounds_ft, spacing_ft, feet, output = mosaic("2226", options...)
				@test occursin("Projection units: US survey feet", output)
				@test same_values(bounds_ft .* foot, bounds, 0.001)
				@test same_values(spacing, [1.0, 1.0], 0.0001)
				@test same_values(spacing_ft, [1.0, 1.0] ./ foot, 0.0001)
				@test count(<(99990.0), meters) > 40
				@test same_values(meters, feet, 0.01)
			end

			# feet are the feet of the projection
			_, spacing, _, _ = mosaic("2226", lonlat, "--data-type=4", "--grid-spacing=3/3/feet!")
			@test abs(spacing[1] - 3.0) <= 1.0e-6

			# LTM in lower case is the same projection; with an origin it used to be refused
			upper = mosaic("2226", lonlat, "--data-type=4", "--grid-spacing=1", "--projection=LTM-120.01/39.21")
			lower = mosaic("2226", lonlat, "--data-type=4", "--grid-spacing=1", "--projection=ltm-120.01/39.21")
			@test lower[1:3] == upper[1:3]

			# an unknown projection is an error; the exit status used to be 0
			output, code = mbrun(vcat(program, [lonlat, "--projection=EPSG:99999", "--grid-spacing=1", "--output=refused"]);
			                     stderr_to_stdout = true)
			@test code == 12
			@test occursin("not found in database", output)

			# WGS84 given with -J is the same as no -J
			mbcheck(vcat(program, [lonlat, "--data-type=4", "--grid-spacing=1", "--output=geographic"]); stderr_to_stdout = true)
			mosaic("4326", lonlat, "--data-type=4", "--grid-spacing=1")
			@test grid_text("grid.asc") == grid_text("geographic.asc")

			# in another datum (EPSG:4267, NAD27) the bounds are in that datum, and the mosaic has the values
			# of the WGS84 mosaic of the same area. The shift was calculated with cs2cs from PROJ: 89 m east
			# and 10 m north
			_, _, _, output = mosaic("4267", "--grid-spacing=1")
			small = nad27_bounds("-120.0119/-120.0110/39.2140/39.2154",
			                     "-120.0108694135/-120.0099693971/39.2140881540/39.2154881571", output)
			small === nothing && @test_skip "PROJ lacks grid files and cs2cs was not found"
			for datatype in (small === nothing ? () : ("3", "4"))
				options = ("--data-type=" * datatype, "--grid-spacing=1")
				_, _, values, _ = mosaic("4326", lonlat, options...)
				_, _, values27, output = mosaic("4267", options..., "--bounds=" * small)
				@test occursin("Grid projection: EPSG:4267", output)
				@test count(<(99990.0), values) > 40
				@test same_values(values, values27, 0.01)
			end

			# an area outside the area of use of the datum is an error (EPSG:4230, European Datum 1950)
			output, code = mbrun(vcat(program, [lonlat, "--projection=EPSG:4230", "--grid-spacing=1", "--output=refused"]);
			                     stderr_to_stdout = true)
			@test code != 0
			@test occursin("not inside the area of use", output)
		end
	end
end
