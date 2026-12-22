# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbmosaic command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbmosaic")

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
end
