# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbcopy command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbcopy")

@testset "mbcopy" begin
	@testset "NoArgs" begin
		output, code = mbrun([CMD]; stderr_to_stdout = true)
		@test code == 3
		@test occursin("MBIO Error returned from function <mb_format>", output)
		@test occursin("initialization failed", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("copies an input swath sonar data file to an output", output)
		@test occursin("-Qsleep_factor", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("copies an input swath sonar data file to an output", output)
		@test occursin("-Qsleep_factor", output)
		@test occursin("dbg2", output)
		@test occursin("lonflip", output)
		@test occursin("fbtversion:", output)
	end

	@testset "TooManyStripModes" begin
		output, code = mbrun([CMD, "-n", "-n", "-n"]; stderr_to_stdout = true)
		if code == 0
			@test isempty(output)  # Should always fail if it gets here.
		else
			@test code == 9
			@test occursin("Gave -n more than twice.", output)
		end
	end

	@testset "CommentsAreCopiedWhole" begin
		# The drivers of these formats used to cut each comment off after 7 characters, on reading and
		# in format 231 on writing too. The input is a real EM120 file. Format 231 (lidar) cannot take
		# its pings, so a time window leaves them out.
		source = abspath(joinpath("testdata", "mb56", "nbp1403-filtered-em120.mb56"))
		mbcopy = abspath(CMD)
		mbinfo = joinpath(dirname(mbcopy), "mbinfo" * MB_EXE)
		note = join(fill("comment", 16), ' ')	# 127 characters, the most that format 71 can store
		no_pings = ["-B2030/1/1/0/0/0", "-E2031/1/1/0/0/0"]
		for (format, options) in ((32, String[]), (33, String[]), (71, String[]), (167, String[]), (231, no_pings))
			mktempdir() do tmp
				cd(tmp) do
					cp(source, "line.mb56")
					write("notes.txt", note * "\n")
					copy = "copy.mb$format"
					mbcheck(vcat([mbcopy, "-F56/$format", "-Iline.mb56", "-O" * copy, "-Cnotes.txt"], options);
					        stderr_to_stdout = true)
					output = unixlines(mbcheck([mbinfo, "-C", "-F$format", "-I" * copy]; stderr_to_stdout = true))
					comments = split(split(split(output, "Comments in file")[2], "Data Totals:")[1], '\n')
					for comment in (note, "Control Parameters:", "  Input file:         line.mb56",
					                "  Input MBIO format:  56", "  Output file:        " * copy,
					                "  Output MBIO format: $format", "  Longitude bounds:   -360.000000 360.000000")
						@test "  " * comment in comments
					end
				end
			end
		end
	end

	# TODO(schwehr): Add tests of actual usage.
end
