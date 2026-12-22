# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbprocess command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbprocess")
const MBSET = abspath(mbprog("utilities", "mbset"))
const MB58 = abspath(joinpath("testdata", "mb58", "0008_20111219_210356_METEOR_EM122.snipped.all"))

@testset "mbprocess" begin
	@testset "NoArgs" begin
		output, code = mbrun([CMD]; stderr_to_stdout = true)
		@test code == 2
		@test occursin("Program <mbprocess> requires an input data", output)
		@test occursin("specified with the -I option.", output)
		@test occursin("The default input file is \"datalist.mb-1\".", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("processing swath sonar bathymetry", output)
		@test occursin("mbedit edit save files", output)
		@test occursin("usage:", output)
		@test occursin("-S", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("processing swath sonar bathymetry", output)
		@test occursin("mbedit edit save files", output)
		@test occursin("usage:", output)
		@test occursin("-S", output)
		# No dbg2 info.
	end

	@testset "ThemeCorrectionFileMissing" begin
		# A theme correction file (AMPCORRTHEMEFILE) that cannot be read stops mbprocess before any
		# file is processed, rather than correcting without the themes.
		cmd = abspath(CMD)
		mktempdir() do tmp
			swath = joinpath(tmp, basename(MB58))
			cp(MB58, swath)
			cd(tmp) do
				mbcheck([MBSET, "-I" * swath, "-F58", "-PAMPCORRFILE:table.aga", "-PAMPCORRTHEMEFILE:missing.btc"];
				        stderr_to_stdout = true)
				output, code = mbrun([cmd, "-I" * swath, "-F58"]; stderr_to_stdout = true)
				@test code != 0
				@test occursin("Unable to open theme correction file", output)
				@test isempty(filter(f -> startswith(f, "0008") && endswith(f, "p.mb58"), readdir(tmp)))
				@test !isfile(swath * ".lck")
			end
		end
	end

	# TODO(schwehr): Add tests of actual usage.
end
