# Source hygiene check, run by ctest (test "hygiene").
#
# Fails when the repository contains:
#   - the former product name,
#   - names of AI vendors or assistants,
#   - placeholder markers (TODO, FIXME, lorem ipsum, "not implemented", ...),
#   - URLs that point at hosts other than file-format namespace authorities,
#     loopback addresses and reserved example domains,
#   - code that could send data off the computer: outbound sockets or name
#     lookups in src/ (the server only listens on loopback), and beacon,
#     WebSocket, EventSource or XMLHttpRequest calls in ui/ (the interface
#     only calls the local /api/ endpoints with fetch and relative paths).
#
# Usage: cmake -DROOT=<repository root> -P hygiene.cmake

if(NOT ROOT)
    message(FATAL_ERROR "ROOT is not set")
endif()

file(GLOB_RECURSE files RELATIVE "${ROOT}"
    "${ROOT}/src/*" "${ROOT}/ui/*" "${ROOT}/tests/*" "${ROOT}/docs/*" "${ROOT}/cmake/*"
    "${ROOT}/CMakeLists.txt" "${ROOT}/README.md")
list(FILTER files EXCLUDE REGEX "^cmake/hygiene\\.cmake$")

# Case-insensitive word lists. The check itself is excluded above so the
# lists can be spelled out here.
set(banned_words
    "khz"
    "openai" "anthropic" "claude" "chatgpt" "gpt-[0-9]" "copilot" "gemini" "deepmind"
    "mistral" "llama" "bard" "grok" "perplexity"
    "todo" "fixme" "xxx+" "lorem ipsum" "not implemented" "coming soon" "placeholder code"
    "dummy data" "fake data" "mock data")

set(allowed_hosts
    "schemas\\.openxmlformats\\.org" "schemas\\.microsoft\\.com" "purl\\.org" "www\\.w3\\.org"
    "127\\.0\\.0\\.1" "localhost" "\\[::1\\]" "([A-Za-z0-9-]+\\.)*example\\.(com|org|net)")

# Network egress patterns per directory (case-sensitive regular expressions).
# getaddrinfo is allowed in ns_http.c only, where it resolves the loopback
# address the server binds to.
set(egress_src
    "[^a-z_]connect[ ]*\\(" "sendto[ ]*\\(" "gethostbyname" "curl_easy" "WinHttp" "InternetOpen")
set(egress_ui
    "sendBeacon" "WebSocket" "EventSource" "XMLHttpRequest" "importScripts" "navigator\\.serviceWorker")

set(problems "")
foreach(f IN LISTS files)
    if(IS_DIRECTORY "${ROOT}/${f}")
        continue()
    endif()
    file(READ "${ROOT}/${f}" content)
    string(TOLOWER "${content}" lower)
    foreach(w IN LISTS banned_words)
        # Whole-word match: not preceded or followed by a letter.
        if(lower MATCHES "(^|[^a-z])(${w})([^a-z]|$)")
            string(APPEND problems "  ${f}: contains \"${CMAKE_MATCH_2}\"\n")
        endif()
    endforeach()
    if(f MATCHES "^src/")
        foreach(p IN LISTS egress_src)
            if(content MATCHES "${p}")
                string(APPEND problems "  ${f}: outbound network call matching ${p}\n")
            endif()
        endforeach()
        if(content MATCHES "getaddrinfo" AND NOT f STREQUAL "src/ns_http.c")
            string(APPEND problems "  ${f}: name lookup outside the loopback listener\n")
        endif()
    elseif(f MATCHES "^ui/")
        foreach(p IN LISTS egress_ui)
            if(content MATCHES "${p}")
                string(APPEND problems "  ${f}: network call matching ${p}\n")
            endif()
        endforeach()
    endif()
    string(REGEX MATCHALL "https?://[A-Za-z0-9.:-]+" urls "${content}")
    foreach(u IN LISTS urls)
        set(ok FALSE)
        foreach(h IN LISTS allowed_hosts)
            if(u MATCHES "^https?://${h}(:|$)")
                set(ok TRUE)
            endif()
        endforeach()
        if(NOT ok)
            string(APPEND problems "  ${f}: external URL ${u}\n")
        endif()
    endforeach()
endforeach()

list(LENGTH files nfiles)
if(problems)
    message(FATAL_ERROR "hygiene check failed:\n${problems}")
endif()
message(STATUS "hygiene: ${nfiles} files clean")
