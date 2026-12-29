# Native-Sheet

Self-contained C11 spreadsheet engine and embedded browser UI in a single `1.85 MB` binary (`libc` + `libm` only, zero third-party runtime dependencies).

## Verified Features

- **461 worksheet functions (`461/461` covered by tests):** math, statistics, distributions, text, date/time, lookup, logic, financial, and engineering functions.
- **Self-contained file I/O (no zlib, no libxml2):** built-in DEFLATE, ZIP, XML, CSV/TSV, and `.xlsx` reader/writer (`src/ns_deflate.c`, `src/ns_zip.c`, `src/ns_xml.c`, `src/ns_csv.c`, `src/ns_xlsx_read.c`, `src/ns_xlsx_write.c`).
- **Workbook engine & analysis:** formula parser/evaluator, dependency recalculation, number formatting, pivot tables, query/filter, and analysis helpers.
- **Single-binary CLI + loopback browser UI:** assets under `ui/` are compiled directly into `native-sheet`; the HTTP server binds to `127.0.0.1` only and requires a per-session access token.

## Build & Test

Requires a C11 compiler and CMake 3.16+.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

AddressSanitizer + UndefinedBehaviorSanitizer build:

```sh
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DNS_SANITIZE=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure
```

Verified test totals (`GCC 15.2.0`, `-Wall -Wextra -Wshadow -Wvla -Werror`, Release and ASan+UBSan):
- `formulas`: `1,025 passed, 0 failed` (`461/461` functions covered)
- `engine`: `80 passed, 0 failed`
- `io`: `65 passed, 0 failed`
- `app`: `178 passed, 0 failed`
- Total: `1,348 passed, 0 failed` (`0.36 s` Release, `5.31 s` ASan+UBSan)

## CLI Usage

```sh
native-sheet [FILE] [--port N] [--host ADDR] [--no-browser] [--user NAME] [--ui-dir DIR]
native-sheet eval FORMULA          # evaluate a formula and print the result
native-sheet convert IN OUT        # convert between .xlsx, .csv, and .tsv
native-sheet recalc IN [OUT]       # recalculate a workbook and save it
native-sheet functions             # list all worksheet functions
native-sheet --version
```

## License

See [LICENSE](LICENSE).
