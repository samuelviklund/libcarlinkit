cmake_minimum_required(VERSION 3.10)

# libFuzzer harnesses.  Run one as: ./tests/fuzz/fuzz_process -max_total_time=60
foreach(name fuzz_process fuzz_json fuzz_framing)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE carlinkit_testlib -fsanitize=fuzzer)
endforeach()
