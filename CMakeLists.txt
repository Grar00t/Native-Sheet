cmake_minimum_required(VERSION 3.16)
project(native_sheet C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(NS_SANITIZE "Build with AddressSanitizer and UBSan (GCC/Clang)" OFF)
option(NS_WERROR "Treat warnings as errors" ON)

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
)

add_library(nscore STATIC ${NS_CORE_SOURCES})
target_include_directories(nscore PUBLIC src)
if(NOT WIN32)
    target_link_libraries(nscore PUBLIC m)
endif()

enable_testing()

add_executable(test_formulas tests/test_formulas.c)
target_link_libraries(test_formulas PRIVATE nscore)
file(GLOB NS_FORMULA_TESTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/formulas/*.txt)
add_test(NAME formulas COMMAND test_formulas ${NS_FORMULA_TESTS})

add_executable(test_engine tests/test_engine.c)
target_link_libraries(test_engine PRIVATE nscore)
add_test(NAME engine COMMAND test_engine)

add_executable(test_io tests/test_io.c)
target_link_libraries(test_io PRIVATE nscore)
add_test(NAME io COMMAND test_io)
