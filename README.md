# Native Sheet

Native Sheet is a spreadsheet application that runs entirely on one computer.
A single executable contains the calculation engine (C11, no third-party
libraries), readers and writers for `.xlsx` and CSV, and a local web server
that serves the user interface to a browser on the same machine. Nothing is
downloaded at run time, there is no telemetry, and no request leaves the
computer; the test suite enforces this (see [docs/SECURITY.md](docs/SECURITY.md)).

## Build

Requirements: a C11 compiler (GCC, Clang or MSVC) and CMake 3.16 or newer.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The user interface in `ui/` is compiled into the executable at build time by
`cmake/embed_assets.cmake`. Build options:

| Option          | Default | Effect                                            |
|-----------------|---------|---------------------------------------------------|
| `NS_WERROR`     | `ON`    | Treat compiler warnings as errors                  |
| `NS_SANITIZE`   | `OFF`   | Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang) |

The code is written for POSIX systems and Windows (Winsock, `FindFirstFile`,
`ShellExecute`). It is built and tested on Linux with GCC and Clang; the
Windows code paths have not been compiled in this repository's test runs.

## Run

```sh
./build/native-sheet [FILE] [--port N] [--no-browser] [--user NAME]
```

The server binds to `127.0.0.1` (or `::1` with `--host ::1`) on a free port,
prints an address such as `http://127.0.0.1:43127/#token=…` and opens it in
the default browser. The token in the address is required for every API
request; see [docs/SECURITY.md](docs/SECURITY.md). Stop the server with
Ctrl+C or File > Close. Unsaved work is written to a recovery file in the
temporary directory when the server stops.

Batch subcommands:

```sh
native-sheet eval '=SUM(SEQUENCE(10))'     # prints 55
native-sheet convert in.csv out.xlsx       # .xlsx, .csv, .tsv in either direction
native-sheet recalc book.xlsx [out.xlsx]   # recalculate and save
native-sheet functions                     # list the worksheet functions
```

During UI development, `--ui-dir ui` serves the files from disk instead of
the embedded copy, so edits only need a browser reload.

## Tests

`ctest` runs six suites:

| Test       | Source                   | Covers |
|------------|--------------------------|--------|
| `formulas` | `tests/test_formulas.c`, `tests/formulas/*.txt` | 1,200+ formula cases; fails if any registered worksheet function has no test |
| `engine`   | `tests/test_engine.c`    | Storage, recalculation order, cycles, spills, structural edits, undo snapshots |
| `io`       | `tests/test_io.c`        | DEFLATE, ZIP, XML, CSV, XLSX round trips and malformed input |
| `app`      | `tests/test_app.c`       | Every feature command through the JSON API (sort, filter, PivotTables, Solver, analysis tools, queries, tables, names, rules, protection, macros, …) |
| `server`   | `tests/test_server.c`    | Host/Origin/token policy, path validation, HTTP parsing limits over a real socket |
| `hygiene`  | `cmake/hygiene.cmake`    | Fails on the former product name, AI vendor names, placeholder markers, external URLs, or code that could send data off the computer |

The formula coverage rule and the hygiene check exist so that a function or
feature cannot be added as an empty shell: every function needs a test with
an independently computed expected value, and the tree may not contain
stand-in text or links to outside resources.

## Repository layout

```
src/          engine, file formats, features, command API, HTTP server, CLI
  ns_base.*     allocation, buffers, UTF-8, dates/time, random, files
  ns_json.*     JSON tree used for metadata and the API
  ns_core.h     values, workbook model, formula AST, evaluation interfaces
  ns_value.c    value helpers, number parsing, comparison
  ns_book.c     workbook/sheet storage, styles, names
  ns_struct.c   insert/delete/shift/copy/move, snapshots for undo
  ns_parse.c    formula tokenizer, parser, serializer, reference adjustment
  ns_eval.c     evaluator: arrays, references, LAMBDA, structured references
  ns_calc.c     dependency tracking, dirty propagation, recalculation, spills
  ns_numfmt.c   number format rendering
  ns_func.c fn_*.c  461 worksheet functions
  ns_deflate.c ns_zip.c ns_xml.c ns_csv.c ns_xlsx_read.c ns_xlsx_write.c
  ns_crypto.c   SHA-512, base64, ECMA-376 protection hashes
  ns_features.c conditional formats, validation, sort, filter, fill, find,
                subtotals, consolidation, Goal Seek, data tables, auditing
  ns_pivot.c    PivotTables
  ns_analysis.c Solver, analysis tools, forecast sheets
  ns_query.c    queries (get and transform)
  ns_api.c      JSON command API, transactions, undo/redo, protection
  ns_server.c   request policy and routing;  ns_http.c  HTTP/1.1 server
  ns_main.c     command line
ui/           browser interface (HTML, CSS, ES modules; no frameworks)
tests/        test programs and formula case files
cmake/        asset embedding and the hygiene check
docs/         technical documentation
```

## Documentation

- [docs/ENGINE.md](docs/ENGINE.md): data model, formula language, evaluation and recalculation.
- [docs/FILE-FORMATS.md](docs/FILE-FORMATS.md): XLSX, CSV, ZIP/DEFLATE and XML handling.
- [docs/API.md](docs/API.md): the JSON command API used by the interface and by scripts.
- [docs/FEATURES.md](docs/FEATURES.md): feature implementation notes, metadata schemas and what is not included.
- [docs/UI.md](docs/UI.md): structure of the browser interface.
- [docs/SECURITY.md](docs/SECURITY.md): threat model and controls.

## License

Mirror License v1.0 (reciprocal terms): the terms you receive follow the
license you apply to your own distributed software. See [LICENSE](LICENSE).
