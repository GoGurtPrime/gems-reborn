cmake_minimum_required(VERSION 3.16)
project(gems-reborn C)

set(CMAKE_C_STANDARD 99)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(z80 STATIC third_party/z80/z80.c)
add_library(opn2 STATIC third_party/nuked-opn2/ym3438.c)

add_library(gemscore STATIC core/gems.c core/psg.c core/dcb.c)
target_link_libraries(gemscore PUBLIC z80 opn2)
if(NOT MSVC)
  target_compile_options(gemscore PRIVATE -Wall -Wextra)
endif()

add_executable(gemsplay tools/gemsplay.c)
target_link_libraries(gemsplay PRIVATE gemscore)

# The test needs a copy of the GEMS 2.5 kit, which is not part of this
# repository:  ctest  after configuring with  -DGEMS_KIT=<path>
add_executable(test_ship tests/test_ship.c)
target_link_libraries(test_ship PRIVATE gemscore)
if(GEMS_KIT)
  enable_testing()
  add_test(NAME ship COMMAND test_ship ${GEMS_KIT})
endif()

# Each part of the project keeps its targets in its own file.
include(cmake/formats.cmake OPTIONAL)   # bank and editor file formats
include(cmake/app.cmake OPTIONAL)       # the Windows application
include(cmake/envsample.cmake OPTIONAL)   # modulator and sample behaviour against the driver
include(cmake/sequence.cmake OPTIONAL)    # sequence editor: MIDI files, editor sources
