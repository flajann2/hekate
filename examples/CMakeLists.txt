foreach(EX simple subcommands)
  add_executable(${EX} ${EX}.cpp)
  target_link_libraries(${EX} PRIVATE hekate::hekate)
  target_compile_options(${EX} PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)
endforeach()
