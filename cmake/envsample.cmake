# Driver-behaviour tests for modulators (envelopes) and samples:
#   test_envsample <path to GEMS 2.5 kit>
add_executable(test_envsample tests/test_envsample.c)
target_link_libraries(test_envsample PRIVATE gemsformats gemscore)
if(MSVC)
  target_compile_definitions(test_envsample PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_link_libraries(test_envsample PRIVATE m)
endif()
if(GEMS_KIT)
  enable_testing()
  add_test(NAME envsample COMMAND test_envsample ${GEMS_KIT})
endif()
