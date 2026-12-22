# Copyright 2019 Google Inc. All Rights Reserved.
#
# See README file for copying and redistribution conditions.

# Tests for mbdatalist command line app.

include(joinpath(@__DIR__, "..", "mbtest.jl"))

const CMD = mbprog("utilities", "mbdatalist")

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
end
