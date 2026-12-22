# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mblist command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mblist")
const MB58 = abspath(joinpath("testdata", "mb58", "0008_20111219_210356_METEOR_EM122.snipped.all"))
const MB21 = abspath(joinpath("testdata", "mb21", "TN136HS.309.snipped.mb21"))

@testset "mblist" begin
	@testset "NoArgs" begin
		output, code = mbrun([CMD]; stderr_to_stdout = true)
		@test code == 2
		@test occursin("Unable to open data list file:", output)
		@test occursin("datalist.mb-1", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("prints the specified contents of a swath data", output)
		@test occursin("usage:", output)
		@test occursin("-Zsegment", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("prints the specified contents of a swath data", output)
		@test occursin("usage:", output)
		@test occursin("-Zsegment", output)
		@test occursin("dbg2", output)
		@test occursin("lonflip", output)
		@test occursin("projection_pars:", output)
	end

	@testset "InvalidBeamRange" begin
		# An unparsable beam range used to leave the beam range uninitialized, so mblist could loop
		# over a random number of beams for every ping.
		for arg in ("-MC", "-M5", "-MX", "--beam-range=C", "--beam-range=X")
			output, code = mbrun([CMD, arg]; stderr_to_stdout = true)
			@test code == 9
			@test occursin("Invalid beam range:", output)
			@test occursin("usage:", output)
		end
	end

	@testset "ValidBeamRange" begin
		# Valid beam ranges are accepted; mblist then stops because there is no input file.
		for arg in ("-M10/20", "-MA", "-MX20", "--beam-range=10/20")
			output, code = mbrun([CMD, arg]; stderr_to_stdout = true)
			@test code == 2
			@test !occursin("Invalid beam range:", output)
			@test occursin("Unable to open data list file:", output)
		end
	end

	@testset "InvalidPixelRange" begin
		# Same as InvalidBeamRange for the sidescan pixel range.
		for arg in ("-NC", "-N5", "--pixel-range=C")
			output, code = mbrun([CMD, arg]; stderr_to_stdout = true)
			@test code == 9
			@test occursin("Invalid pixel range:", output)
			@test occursin("usage:", output)
		end
	end

	@testset "ValidPixelRange" begin
		for arg in ("-N10/20", "-NA", "--pixel-range=10/20")
			output, code = mbrun([CMD, arg]; stderr_to_stdout = true)
			@test code == 2
			@test !occursin("Invalid pixel range:", output)
			@test occursin("Unable to open data list file:", output)
		end
	end

	@testset "DumpModeRadiometry" begin
		# Dump mode 6 prints one line of 22 columns per beam: time, beam, beamflag, acrosstrack,
		# amplitude, amplitude and sidescan level states, sector, frequency, pulse length, absorption,
		# source level, receiver sensitivity, gain, BSN, BSO, crossover angle, calibration offset,
		# range to normal incidence, the mean of the beam's sidescan samples, the beam angle relative
		# to the receive array and the sound speed at the transducer.
		lines = split(unixlines(mbcheck([CMD, "-I" * MB58, "-D6"])), '\n'; keepempty = false)
		@test length(lines) == 2 * 432
		@test all(length(split(line, '\t')) == 22 for line in lines)
		first_line = split(lines[1], '\t')
		@test first_line[2] == "0"
		# source level, receiver sensitivity, range loss: without XYZ 88 detection info bit 4 (as in
		# this 2011 file) the beam reflectivity's area is not documented
		@test first_line[6] == "7"
		@test first_line[7] == "31"	# the same and the angle model
		@test first_line[12] == "nan"	# source level is not recorded in .all data
		@test first_line[16] == "-34.00"
	end

	@testset "DumpModeRadiometryTextOnly" begin
		output, code = mbrun([CMD, "-D6", "-A"]; stderr_to_stdout = true)
		@test code == 9
		@test occursin("writes text only", output)
	end

	@testset "DumpModeRadiometryNotAvailable" begin
		output, code = mbrun([CMD, "-I" * MB21, "-D6"]; stderr_to_stdout = true)
		@test code == 14
		@test occursin("Backscatter radiometry is not available for format 21", output)
	end

	# TODO(schwehr): Add tests of actual usage.
end
