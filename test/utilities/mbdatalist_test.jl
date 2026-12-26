# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbdatalist command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbdatalist")
# synthetic swath data writer built in the build's test/utilities (test/utilities/mbcube_synthetic.cc)
const SYNTHETIC = isempty(MB_BUILD_DIR) ? abspath("mbcube_synthetic" * MB_EXE) :
                  joinpath(MB_BUILD_DIR, "test", "utilities", "mbcube_synthetic" * MB_EXE)

# Run mbdatalist on a datalist in a directory holding the given files.
function run_in_directory(files, datalist)
	cmd = abspath(CMD)
	mktempdir() do directory
		for (name, contents) in files
			path = joinpath(directory, name)
			mkpath(dirname(path))
			write(path, contents)
		end
		output, code = cd(() -> mbrun([cmd, "-F-1", "-I", datalist]; stderr_to_stdout = true), directory)
		return unixlines(output), code
	end
end

const BINARY = vcat(UInt8[1, 0, 2, 0], fill(UInt8('a'), 5000))

@testset "mbdatalist" begin
	@testset "NoArgs" begin
		output, code = mbrun([CMD]; stderr_to_stdout = true)
		@test code == 2
		@test occursin("Unable to open data list file:", output)
		@test occursin("datalist.mb-1", output)
	end

	@testset "Help" begin
		output = mbcheck([CMD, "-h"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("mbdatalist parses recursive datalist files", output)
		@test occursin("-Rw/e/s/n", output)
		@test occursin("-U", output)
	end

	@testset "HelpVerbose2" begin
		output = mbcheck([CMD, "-h", "-V", "-V"]; stderr_to_stdout = true)
		@test occursin("Version", output)
		@test occursin("mbdatalist parses recursive datalist files", output)
		@test occursin("-Rw/e/s/n", output)
		@test occursin("-U", output)
		@test occursin("dbg2", output)
		@test occursin("lonflip", output)
		@test occursin("timegap:", output)
	end

	@testset "RecursiveDatalist" begin
		output, code = run_in_directory(["top.mb-1" => "sub/datalist.mb-1 -1\n",
		                                 "sub/datalist.mb-1" => "a.mb89 89 2.0\nunknown\nb.mb88\nmissing.mb89\n",
		                                 "sub/a.mb89" => "x", "sub/b.mb88" => "x"], "top.mb-1")
		@test code == 0
		@test split(output, '\n')[1:2] == ["sub/a.mb89 89 2.000000", "sub/b.mb88 88 1.000000"]
		@test !occursin("missing", output)
	end

	@testset "BinaryFileIsNoDatalist" begin
		# A swath file in place of a datalist: its bytes were taken for file names.
		output, code = run_in_directory(["swath.mb89" => BINARY], "swath.mb89")
		@test code == 2
		@test occursin("swath.mb89 is not a datalist but a binary file", output)
		@test occursin("Unable to open data list file: swath.mb89", output)
	end

	@testset "BinaryFileInDatalistIsSkipped" begin
		output, code = run_in_directory(["top.mb-1" => "swath.mb89 -1\na.mb89 89\n", "swath.mb89" => BINARY,
		                                 "a.mb89" => "x"], "top.mb-1")
		@test code == 0
		@test occursin("a.mb89 89 1.000000", output)
	end

	@testset "LongEntriesAreSkipped" begin
		# With ".par" or the directory added, the paths exceed 1023 characters.
		long = "b"^1021 * "\na.mb89 89\n"
		output, code = run_in_directory(["top.mb-1" => long, "a.mb89" => "x"], "top.mb-1")
		@test code == 0
		@test occursin("a.mb89 89 1.000000", output)
		output, code = run_in_directory(["directory/top.mb-1" => long, "directory/a.mb89" => "x"], "directory/top.mb-1")
		@test code == 0
		@test occursin("directory/a.mb89 89 1.000000", output)
	end

	@testset "PathsWithBlanks" begin
		# Real files with blanks in their paths, in a datalist and in a datalist that it references,
		# with and without a format: all are listed and their data are read.
		testdata = abspath("testdata")
		files = ["line 58 a.mb58" => "mb58/0008_20111219_210356_METEOR_EM122.snipped.all",
		         "leg 2/line 51.mb51" => "mb51/tahoe_98_134.0.em1000.mb51",
		         "leg 2/line  3.mb51" => "mb51/tahoe_98_134.0.em1000.mb51"]
		env = mbenv()
		env["PATH"] = join([dirname(abspath(CMD)), get(env, "PATH", "")], Sys.iswindows() ? ';' : ':')
		cmd = [abspath(CMD), "-F-1", "-I", "my survey/top.mb-1"]
		mktempdir() do tmp
			cd(tmp) do
				mkpath("my survey/leg 2")
				for (name, source) in files
					cp(joinpath(testdata, source), joinpath("my survey", name))
				end
				write("my survey/top.mb-1", "line 58 a.mb58 58 2.0\nleg 2/my list.mb-1 -1 3.0\n")
				write("my survey/leg 2/my list.mb-1", "line 51.mb51 51  \r\nno such line.mb51 51 1.0\nline  3.mb51\n")

				output = unixlines(mbcheck(cmd; stderr_to_stdout = true, env))
				@test split(output, '\n')[1:3] == ["my survey/line 58 a.mb58 58 2.000000",
				                                   "my survey/leg 2/line 51.mb51 51 3.000000",
				                                   "my survey/leg 2/line  3.mb51 51 3.000000"]
				output = unixlines(mbcheck(vcat(cmd, "-V"); stderr_to_stdout = true, env))
				@test occursin("Datalist entry skipped because it could not be opened!", output)
				@test occursin("my survey/leg 2/no such line.mb51\n", output)

				# -O makes the ancillary files from the data
				mbcheck(vcat(cmd, "-O"); stderr_to_stdout = true, env)
				for (name, _) in files
					@test occursin(r"Number of Records: +[1-9]", read(joinpath("my survey", name * ".inf"), String))
				end
			end
		end
	end

	@testset "PrefixAppliesToItsEntryOnly" begin
		# an R:, P: or A: prefix on an entry that is skipped (here: a file that does not exist) must not
		# change which file the next entry resolves to
		files = ["a.mb89" => "x", "ap.mb89" => "x", "a.mb89.par" => "OUTFILE ap.mb89\n", "nav.txt" => "x"]
		for (lines, expected) in (("P:a.mb89 89\n", "ap.mb89"),
		                          ("P:missing.mb89 89\na.mb89 89\n", "a.mb89"),
		                          ("A:missing.mb89 89 1.0 nav.txt\na.mb89 89\n", "a.mb89"),
		                          ("\$PROCESSED\nR:a.mb89 89\n", "a.mb89"),
		                          ("\$PROCESSED\nR:missing.mb89 89\na.mb89 89\n", "ap.mb89"))
			output, code = run_in_directory(vcat(files, "top.mb-1" => lines), "top.mb-1")
			@test code == 0
			@test split(output, '\n')[1] == expected * " 89 1.000000"
		end
	end

	@testset "AltNavAppliesToItsEntryOnly" begin
		# the alternate navigation of a skipped A: entry must not be applied to the next entry; mbinfo
		# reads its datalist with mb_datalist_read3()
		if !isfile(SYNTHETIC)
			@test_skip "mbcube_synthetic not built"
		else
			mbinfo = joinpath(dirname(abspath(CMD)), "mbinfo" * MB_EXE)
			mktempdir() do tmp
				cd(tmp) do
					mbcheck([SYNTHETIC, joinpath(tmp, "a.mb71"), "flat", "100", "0"])
					# navigation one degree east of the file's own (its pings start at 1.7e9 s)
					write("nav.txt", "2023 11 14 22 13 10.0 1699999990.0 -123.5 40.8 0 3.6 0 0 0 0 0\n" *
					                 "2023 11 14 22 25 0.0 1700000700.0 -123.5 40.81 0 3.6 0 0 0 0 0\n")
					function west(lines)
						write("datalist.mb-1", lines)
						output = unixlines(mbcheck([mbinfo, "-Idatalist.mb-1"]; stderr_to_stdout = true))
						line = first(filter(startswith("Minimum Longitude"), split(output, '\n')))
						return parse(Float64, split(line)[3])
					end
					@test west("a.mb71 71\n") < -124.4
					@test west("A:a.mb71 71 1.0 nav.txt\n") > -123.6
					@test west("A:missing.mb71 71 1.0 nav.txt\na.mb71 71\n") < -124.4
				end
			end
		end
	end
end
