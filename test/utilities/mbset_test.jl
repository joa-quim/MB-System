# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbset command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbset")
const MB58 = abspath(joinpath("testdata", "mb58", "0008_20111219_210356_METEOR_EM122.snipped.all"))

# f(set, swath, folder) with a scratch copy of a swath file; set(options...) runs mbset on it and
# returns the text of the parameter file
function with_swath(f; subfolder = "")
	cmd = abspath(CMD)
	mktempdir() do tmp
		folder = isempty(subfolder) ? tmp : mkdir(joinpath(tmp, subfolder))
		swath = joinpath(folder, basename(MB58))
		cp(MB58, swath)
		function set(options...)
			cd(() -> mbcheck(vcat([cmd, "-I" * swath, "-F58"], collect(String, options)); stderr_to_stdout = true), tmp)
			return unixlines(read(swath * ".par", String))
		end
		f(set, swath, folder)
	end
end

@testset "mbset" begin
	@testset "NoArgs" begin
		output, code = mbrun([CMD]; stderr_to_stdout = true)
		@test code == 2
		@test occursin("Unable to open data list file:", output)
		@test occursin("datalist.mb-1", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("setting values in an mbprocess parameter file", output)
		@test occursin("usage:", output)
		@test occursin("-PPARAMETER:value", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("setting values in an mbprocess parameter file", output)
		@test occursin("usage:", output)
		@test occursin("-PPARAMETER:value", output)
		# No dbg2 info printed.
	end

	@testset "BackscatterLevelKeywords" begin
		# The BSLEVEL keywords go into the parameter file only when the reduction is on, so parameter
		# files of everyone else stay as they were.
		with_swath() do set, _, _
			text = set("-PAMPCORRANGLE:45")
			@test occursin("AMPCORRANGLE 45.000000", text)
			@test !occursin("BSLEVEL", text)
			# Lambert's law flattening is kept by default (imagery)
			@test occursin("BSLEVELLAMBERT 0\n", set("-PBSLEVELMODE:1"))
			text = set("-PBSLEVELMODE:1", "-PBSLEVELSLOPE:3", "-PBSLEVELBEAMWIDTH:1.5/2.0", "-PBSLEVELLAMBERT:1")
			@test occursin("BSLEVELMODE 1\n", text)
			@test occursin("BSLEVELSLOPE 3\n", text)
			@test occursin("BSLEVELBEAMWIDTH 1.500000/2.000000\n", text)
			@test occursin("BSLEVELLAMBERT 1\n", text)
			@test occursin("AMPCORRANGLE 45.000000", text)
		end
	end

	@testset "PathsWithBlanks" begin
		# File paths given with -P keep their blanks, in the parameter file and when mbset reads that
		# file again to change another value.
		with_swath(; subfolder = "survey data") do set, _, folder
			nav = joinpath(folder, "nav file.txt")
			svp = joinpath(folder, "sound speed.svp")
			touch(nav)
			touch(svp)
			set("-PNAVFILE:" * nav, "-PSVPFILE:" * svp)
			text = set("-PAMPCORRANGLE:45")
			navfile = match(r"^NAVFILE (.*)$"m, text)
			svpfile = match(r"^SVPFILE (.*)$"m, text)
			@test navfile !== nothing && endswith(navfile[1], "nav file.txt")
			@test svpfile !== nothing && endswith(svpfile[1], "sound speed.svp")
			@test navfile !== nothing && normpath(joinpath(folder, navfile[1])) == normpath(nav)
		end
	end

	@testset "BackscatterPatternKeywords" begin
		# The BSPATTERN keywords go into the parameter file only when set; the file name (made a full
		# path where it cannot be written relative to the data) turns the mode on and stays in the
		# parameter file when the mode is turned off.
		with_swath() do set, _, _
			@test !occursin("BSPATTERN", set("-PAMPCORRANGLE:45"))
			text = set("-PBSPATTERNFILE:survey.bsp")
			@test occursin("BSPATTERNMODE 1\n", text)
			@test occursin(r"BSPATTERNFILE \S*survey\.bsp\n", text)
			text = set("-PBSPATTERNMODE:0")
			@test occursin("BSPATTERNMODE 0\n", text)
			@test occursin(r"BSPATTERNFILE \S*survey\.bsp\n", text)
		end
	end

	@testset "BackscatterAbsorptionKeywords" begin
		# BSLEVELABSORPTION and BSLEVELABSORPTIONFILE are written with the level reduction only when
		# set; the file name turns the mode on, and the mode can be turned off again without losing
		# the file name.
		with_swath() do set, _, _
			@test !occursin("BSLEVELABSORPTION", set("-PBSLEVELMODE:1"))
			text = set("-PBSLEVELABSORPTIONFILE:cast.ctd")
			@test occursin("BSLEVELABSORPTION 1\n", text)
			@test occursin(r"BSLEVELABSORPTIONFILE \S*cast\.ctd\n", text)
			text = set("-PBSLEVELABSORPTION:0")
			@test occursin("BSLEVELABSORPTION 0\n", text)
			@test occursin(r"BSLEVELABSORPTIONFILE \S*cast\.ctd\n", text)
		end
	end

	@testset "ThemeCorrectionKeywords" begin
		# AMPCORRTHEMEFILE and SSCORRTHEMEFILE go into the parameter file only when set, and each is
		# read back as written.
		with_swath() do set, _, _
			@test !occursin("THEMEFILE", set("-PAMPCORRANGLE:45"))
			text = set("-PAMPCORRTHEMEFILE:themes.btc")
			@test occursin(r"AMPCORRTHEMEFILE \S*themes\.btc\n", text)
			@test !occursin("SSCORRTHEMEFILE", text)
			text = set("-PSSCORRTHEMEFILE:other.btc")
			@test occursin(r"AMPCORRTHEMEFILE \S*themes\.btc\n", text)
			@test occursin(r"SSCORRTHEMEFILE \S*other\.btc\n", text)
		end
	end

	# TODO(schwehr): Add tests of actual usage.
end
