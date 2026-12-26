set(tests dump_gsf_test r2sonic_gsf_test gsf_beam_angles_test gsf_kongsberg_test)

# the tests with a .jl script run with julia, the others with python
set(Python3_FIND_FRAMEWORK LAST)
find_package(Python3 COMPONENTS Interpreter)
foreach(test ${tests})
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${test}.jl")
    mb_julia_test(${test})
  elseif(Python3_EXECUTABLE)
    add_test(NAME ${test} COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/${test}.py")
  endif()
endforeach()

# pings written back by mbprocess, tested with one ping of a real EM304 file
if(Python3_EXECUTABLE)
  add_test(NAME gsf_process_test COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/gsf_process_test.py")
endif()

# synthetic R2Sonic multifrequency GSF writer used by r2sonic_gsf_test.py
add_executable(r2sonic_gsf_synthetic r2sonic_gsf_synthetic.cc)
target_include_directories(r2sonic_gsf_synthetic PUBLIC ../../src/gsf)
target_link_libraries(r2sonic_gsf_synthetic PRIVATE mbgsf)

# synthetic GSF writer used by gsf_beam_angles_test.py
add_executable(gsf_beam_angles_synthetic gsf_beam_angles_synthetic.cc)
target_include_directories(gsf_beam_angles_synthetic PUBLIC ../../src/gsf)
target_link_libraries(gsf_beam_angles_synthetic PRIVATE mbgsf)
