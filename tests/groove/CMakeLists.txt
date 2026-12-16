add_executable(clip_groove_test clip_groove_test.cpp)
target_include_directories(clip_groove_test PRIVATE ../../src/deluge)
target_compile_features(clip_groove_test PRIVATE cxx_std_20)
add_test(NAME clip_groove COMMAND clip_groove_test)
