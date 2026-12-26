# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbinfo command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbinfo")
const MB58 = abspath(joinpath("testdata", "mb58", "0008_20111219_210356_METEOR_EM122.snipped.all"))
const MB21 = abspath(joinpath("testdata", "mb21", "TN136HS.309.snipped.mb21"))

@testset "mbinfo" begin
	@testset "NoArgs" begin
		# Report a failure by calling exit(3).  There is no real failure.
		output, code = mbrun([CMD])
		@test code == 3
		@test occursin("initialization failed", output)
	end

	@testset "Help" begin
		@test occursin("basic statistics", mbcheck([CMD, "-h"]))
	end

	# In the Python version this case was shadowed by a second, skipped method of the same name
	# and never ran.
	@testset "DefaultOutputFormat" begin
		output = mbcheck([CMD, "-Itestdata/mb21/TN136HS.309.snipped.mb21"])
		@test occursin("MBIO Data Format ID:  21", output)
	end

	@testset "Backscatter" begin
		# Kongsberg .all (format 58): beam amplitude and sidescan level states and the acquisition
		# parameters of the raw range and angle datagram.
		@test !occursin("Backscatter:", mbcheck([CMD, "-I" * MB58]))
		output = unixlines(mbcheck([CMD, "-I" * MB58, "--backscatter"]))
		@test occursin("Backscatter:", output)
		# without XYZ 88 detection info bit 4 (2011 file) the beam amplitude is range loss only
		@test occursin("Applied to beam amplitude (2 pings):  source level, receiver sensitivity, range loss\n", output)
		@test occursin("Applied to sidescan       (2 pings):  source level, receiver sensitivity, range loss, " *
		               "flat-seafloor area, angle model\n", output)
		@test occursin("Transmit sectors per ping (max):             8", output)
		@test occursin("BS oblique incidence (BSO):      -34.00     -34.00 dB", output)

		# no JSON parser in the standard library: look the values up in the text
		json = mbcheck([CMD, "-I" * MB58, "--backscatter", "-X1"])
		@test occursin(r"\"backscatter\"\s*:", json)
		@test occursin(r"\"pings_with_level_information\"\s*:\s*\"2\"", json)
		@test occursin(r"\"max_transmit_sectors\"\s*:\s*\"8\"", json)
		@test occursin(r"\"minimum_frequency_khz\"\s*:\s*\"11.000\"", json)
	end

	@testset "CommentsAreWhole" begin
		# The drivers of these formats used to cut each comment off after 7 characters.
		for format in (32, 33, 71, 167)
			name = "mb$format/TN136HS.309.snipped.mb$format"
			output = unixlines(mbcheck([CMD, "-C", "-F$format", "-Itestdata/" * name]; stderr_to_stdout = true))
			comments = split(split(split(output, "Comments in file")[2], "Data Totals:")[1], '\n')
			@test comments[2:3] == ["  These data copied by program MBcopy", "  MB-system Version 5.7.6beta1"]
			@test "    Input file:         test/utilities/testdata/mb21/TN136HS.309.snipped.mb21" in comments
			@test "    Output file:        test/utilities/testdata/" * name in comments
		end
	end

	@testset "BackscatterNotAvailable" begin
		output = mbcheck([CMD, "-I" * MB21, "--backscatter"])
		@test occursin("Level information not available for this format", output)
	end

	## TODO DWCaress 7 Jan 2020
	## I attempted to add tests checking both *.inf and *.json output for all
	## available data samples. The script mbinfo_generate.cmd generates *.inf and
	## *.json files for all available data samples, which was done with the code
	## built on a Mac. These tests are done by the Travis-CI service generating
	## the same output under Ubuntu and checking that the two outputs are identical.
	## Currently these tests  succeed for the *.inf files for all samples with
	## valid data, but fail for some samples that don't have valid data. These
	## tests mostly fail for the *.json output including most of the valid samples.
	## In order to get to a state where the Travis testing is succeeding and
	## proceeding through the whole sequence, I have removed the *.inf tests for
	## the non-valid data samples and commented out the *.json tests below.
	## We definitely want the code should pass these tests, but since distributions
	## include the testing, any failing tests need to be skipped temporarily when
	## we generate a release.
	@testset "JsonOutputStyle" begin
		# Skipped: *.json output does not match between Mac and Ubuntu
		@test_skip false
	end

	@testset "DefaultOutputStyle" begin
		# Skipped: *.inf output does not match between Mac and Ubuntu
		@test_skip false
	end
end
