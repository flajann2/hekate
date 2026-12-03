foreach(EX simple subcommands defaults)
  add_executable(${EX} ${EX}.cpp)
  target_link_libraries(${EX} PRIVATE hekate::hekate)
  target_compile_options(${EX} PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /utf-8>)
  set_target_properties(${EX} PROPERTIES
    COMPILE_WARNING_AS_ERROR ${HEKATE_WARNINGS_AS_ERRORS})
endforeach()
