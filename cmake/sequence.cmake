# The sequence editor: Standard MIDI File import and export (plain C, any
# platform) with its test, and the editor's helper sources in the application.
#   test_smf [path to GEMS 2.5 kit]

add_library(gemssmf STATIC core/gemssmf.c)
target_link_libraries(gemssmf PUBLIC gemsformats)
if(MSVC)
  target_compile_definitions(gemssmf PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(gemssmf PRIVATE -Wall -Wextra)
endif()

add_executable(test_smf tests/test_smf.c)
target_link_libraries(test_smf PRIVATE gemssmf gemsformats)
if(MSVC)
  target_compile_definitions(test_smf PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(GEMS_KIT)
  enable_testing()
  add_test(NAME smf COMMAND test_smf ${GEMS_KIT})
endif()

# app/seq/*.cpp: event-list editing, checks, the driver playhead, MIDI file
# dialogs and the sequence self-test (the panel itself is app/panels/sequence_editor.cpp).
if(TARGET gems)
  file(GLOB GEMS_SEQ_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/app/seq/*.cpp)
  target_sources(gems PRIVATE ${GEMS_SEQ_SOURCES})
  target_link_libraries(gems PRIVATE gemssmf)
endif()
