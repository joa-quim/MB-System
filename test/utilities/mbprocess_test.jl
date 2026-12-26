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

	@testset "TideWithRaytracing" begin
		# The tide lifts the sonar and the sea surface together, so the sonar stays at the same depth in
		# the sound velocity profile. With a tide of 3 m all depths are 3 m smaller than without a tide
		# and the distances are the same, also for a sonar only 2 m deep.
		bindir = dirname(abspath(CMD))
		# mbprocess runs mbinfo and mblist by name: use the built programs, not an installed MB-System
		env = mbenv()
		env["PATH"] = join([bindir, get(env, "PATH", "")], Sys.iswindows() ? ';' : ':')

		# Depth, acrosstrack distance, alongtrack distance and sonar depth of every good beam
		function soundings(swath)
			listing = unixlines(mbcheck([joinpath(bindir, "mblist" * MB_EXE), "-I" * swath, "-F58", "-MA", "-OzDEc"]; env))
			return [parse.(Float64, split(line)) for line in split(listing, '\n') if !isempty(strip(line))]
		end

		# Soundings of a real EM122 file recalculated by raytracing with these mbset options
		function raytrace(options)
			mktempdir() do tmp
				cd(tmp) do
					cp(MB58, "in.mb58")
					write("svp.txt", "0 1456\n2 1470\n6 1480\n100 1500\n6000 1550\n")	# slow water at the surface
					write("tide.txt", "0 3\n4000000000 3\n")
					mbcheck(vcat([MBSET, "-Iin.mb58", "-F58", "-PSVPFILE:svp.txt", "-POUTFILE:out.mb58"], options);
					        stderr_to_stdout = true, env)
					mbcheck([joinpath(bindir, "mbprocess" * MB_EXE), "-Iin.mb58", "-F58"]; stderr_to_stdout = true, env)
					return soundings("out.mb58")
				end
			end
		end

		original = soundings(MB58)
		for options in (["-PANGLEMODE:0"], ["-PANGLEMODE:1"], ["-PANGLEMODE:0", "-PDRAFT:2"])
			without = raytrace(options)
			@test length(without) == length(original)
			@test abs(original[1][1] - without[1][1]) > 10	# was recalculated
			tide = raytrace(vcat(options, ["-PTIDEFILE:tide.txt", "-PTIDEFORMAT:1"]))
			@test length(tide) == length(original)
			@test all(maximum(abs.([a[1] - 3, a[2], a[3], a[4] - 3] .- b[1:4])) <= 0.01 for (a, b) in zip(without, tide))
		end
	end

	# TODO(schwehr): Add tests of actual usage.
end
