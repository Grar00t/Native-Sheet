cmake_minimum_required(VERSION 3.16)
project(native_sheet C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(NS_SANITIZE "Build with AddressSanitizer and UBSan (GCC/Clang)" OFF)
# Warnings are errors with GCC and Clang, where every change is built. The
# code has not been through the Visual Studio compiler, whose /W4 warnings
# differ, so there they are reported without stopping the build.
if(MSVC)
    set(NS_WERROR_DEFAULT OFF)
else()
    set(NS_WERROR_DEFAULT ON)
endif()
option(NS_WERROR "Treat warnings as errors" ${NS_WERROR_DEFAULT})

if(MSVC)
    add_compile_options(/W4 /wd4100 /wd4996 /wd4244 /wd4267 /wd4204)
    if(NS_WERROR)
        add_compile_options(/WX)
    endif()
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
    add_compile_options(-Wall -Wextra -Wshadow -Wvla -Wno-unused-parameter)
    if(NS_WERROR)
        add_compile_options(-Werror)
    endif()
endif()

if(NS_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

set(NS_CORE_SOURCES
    src/ns_base.c
    src/ns_json.c
    src/ns_value.c
    src/ns_book.c
    src/ns_struct.c
    src/ns_parse.c
    src/ns_eval.c
    src/ns_calc.c
    src/ns_deps.c
    src/ns_numfmt.c
    src/ns_func.c
    src/fn_math.c
    src/fn_stat.c
    src/fn_text.c
    src/fn_date.c
    src/fn_lookup.c
    src/fn_logic.c
    src/fn_fin.c
    src/fn_eng.c
    src/ns_deflate.c
    src/ns_zip.c
    src/ns_xml.c
    src/ns_csv.c
    src/ns_xlsx_read.c
    src/ns_xlsx_write.c
    src/ns_crypto.c
    src/ns_features.c
    src/ns_pivot.c
    src/ns_analysis.c
    src/ns_query.c
    src/ns_api.c
    src/ns_server.c
    src/ns_http.c
)

add_library(nscore STATIC ${NS_CORE_SOURCES})
target_include_directories(nscore PUBLIC src)
if(NOT WIN32)
    target_link_libraries(nscore PUBLIC m)
endif()

# The browser UI is compiled into the executable.
file(GLOB_RECURSE NS_UI_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ui/*)
set(NS_ASSETS_C ${CMAKE_CURRENT_BINARY_DIR}/ns_assets.c)
add_custom_command(
    OUTPUT ${NS_ASSETS_C}
    COMMAND ${CMAKE_COMMAND} -DUI_DIR=${CMAKE_CURRENT_SOURCE_DIR}/ui -DOUT=${NS_ASSETS_C} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_assets.cmake
    DEPENDS ${NS_UI_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_assets.cmake
    COMMENT "Embedding user interface"
    VERBATIM)

add_executable(native-sheet src/ns_main.c ${NS_ASSETS_C})
target_link_libraries(native-sheet PRIVATE nscore)
if(WIN32)
    target_link_libraries(nscore PUBLIC ws2_32)
    target_link_libraries(native-sheet PRIVATE shell32)
endif()

enable_testing()

add_executable(test_formulas tests/test_formulas.c)
target_link_libraries(test_formulas PRIVATE nscore)
file(GLOB NS_FORMULA_TESTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/formulas/*.txt)
add_test(NAME formulas COMMAND test_formulas ${NS_FORMULA_TESTS})

add_executable(test_engine tests/test_engine.c)
target_link_libraries(test_engine PRIVATE nscore)
add_test(NAME engine COMMAND test_engine)

add_executable(test_recalc tests/test_recalc.c)
target_link_libraries(test_recalc PRIVATE nscore)
add_test(NAME recalc COMMAND test_recalc)

add_executable(test_io tests/test_io.c)
target_link_libraries(test_io PRIVATE nscore)
add_test(NAME io COMMAND test_io)

add_executable(test_server tests/test_server.c)
target_link_libraries(test_server PRIVATE nscore)
add_test(NAME server COMMAND test_server)

add_executable(test_app tests/test_app.c)
target_link_libraries(test_app PRIVATE nscore)
add_test(NAME app COMMAND test_app)

# Fails on the former product name, AI vendor names, placeholder markers and
# external URLs anywhere in the sources, UI, tests and docs.
add_test(NAME hygiene COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/hygiene.cmake)
