# Checks that the GCudaRNG teardown (libs/hap/src/GCUDARng.cpp) prints no cuRAND error at exit.
#
# At process exit the CUDA runtime unloads (atexit) while the GRandomFactory's producer threads may still be
# refilling on the GPU. cuRAND reports that as a generic CURAND_STATUS_LAUNCH_FAILURE, which the
# cuRAND error path must recognise as shutdown rather than print to stderr as "GCudaRNG: cuRAND call
# failed (...)". The race is non-deterministic (about 40% of runs on the reference machine),
# so this guard runs the reproducer many times and fails if the noise appears in ANY run. It is registered
# only when the CUDA RNG backend is built (GEM_USE_CUDA_RNG_ENABLED) -- the defect cannot occur otherwise --
# and chooses GPU random numbers (--gpu_random_numbers), which are off by default.
#
# A run that does not end with 0, or that reports no iteration, fails the guard as well: a program that
# crashes at its start, or refuses --gpu_random_numbers, prints no cuRAND text either.
#
# Driven via `cmake -P` with -DBIN, -DMODULE, -DWORKDIR and optionally -DRUNS.

if(NOT DEFINED RUNS)
    set(RUNS 20)
endif()

set(_bad_runs 0)
foreach(_i RANGE 1 ${RUNS})
    execute_process(
        COMMAND "${BIN}" --individual "${MODULE}" --gpu_random_numbers
        WORKING_DIRECTORY "${WORKDIR}"
        OUTPUT_VARIABLE _out
        ERROR_VARIABLE _err
        RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "Run ${_i} of ${RUNS} ended with ${_rc}:\n${_out}\n${_err}")
    endif()
    # Between the start and the end of the run: a line "0: 1.5" elsewhere may be a parameter
    if(NOT _out MATCHES "Starting an optimization run [^\n]*\n(.*\n)?[0-9]+: \\(?[-+.0-9einf]+.*\nEnd of optimization")
        message(FATAL_ERROR "Run ${_i} of ${RUNS} reported no iteration:\n${_out}\n${_err}")
    endif()
    if(_err MATCHES "cuRAND call failed")
        math(EXPR _bad_runs "${_bad_runs}+1")
    endif()
endforeach()

if(_bad_runs GREATER 0)
    message(FATAL_ERROR
        "GCudaRNG teardown regression: 'cuRAND call failed' appeared on stderr in "
        "${_bad_runs} of ${RUNS} runs. The cuRAND shutdown-noise suppression in "
        "libs/hap/src/GCUDARng.cpp (checkCurand) has regressed.")
endif()

message(STATUS "GCudaRngShutdownNoise: clean -- no cuRAND teardown noise across ${RUNS} runs")
