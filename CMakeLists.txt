cmake_minimum_required(VERSION 3.20)
project(Final_Fantasy_7 LANGUAGES C CXX)
set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH "Shared engine")
include("${PSXRECOMP_ROOT}/cmake/PsxTitle.cmake")
psxrecomp_add_title()

# The donor converter's resource hashes depend on deterministic floating point.
if(MSVC)
    set(_ff7_fp /fp:strict)
else()
    set(_ff7_fp -ffp-contract=off -fno-fast-math)
endif()
set_property(SOURCE src/ff7_pikachu_convert.c src/ff7_ssb64.c
    src/ff7_battle_writer.c src/ff7_detmath.c src/ff7_pk_util.c
    APPEND PROPERTY COMPILE_OPTIONS ${_ff7_fp})
