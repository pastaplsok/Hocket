# Runs hocket-mcp on messages it can parse but not handle (bug sweep area 4,
# findings 2 and 3): a number too big for a double, and a message nested
# 100,000 deep. Each must get an error reply with its request's ID, and
# hocket-mcp must go on to answer the next and exit cleanly when stdin closes.
# Its throwaway version ended hocket-mcp with 0xC0000409 and 0xC00000FD.
# Kept from PR #4's review's throwaway tests: a line that isn't UTF-8, one
# with a raw Ctrl+Z (which Windows' text-mode input takes for the end), and
# one ending in CR LF.
#
#   cmake -DHOCKET_MCP=<exe> -DWORK_DIR=<folder> -P StdioLimitsTest.cmake

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

string(REPEAT "[" 100000 open)
string(REPEAT "]" 100000 close)
string(ASCII 26 ctrl_z)
string(ASCII 255 not_utf8)

set(input "${WORK_DIR}/input.jsonl")
file(WRITE "${input}"
    "{\"jsonrpc\": \"2.0\", \"id\": 1, \"method\": \"initialize\", \"params\": {\"protocolVersion\": \"2025-11-25\", \"capabilities\": {}, \"clientInfo\": {\"name\": \"claude-code\", \"version\": \"1.0\"}}}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 2, \"method\": \"tools/call\", \"params\": {\"name\": \"set_song\", \"arguments\": {\"tempo\": 1e999}}}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 3, \"method\": \"ping\", \"params\": ${open}${close}}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 4, \"method\": \"ping\"}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 5, \"method\": \"ping\", \"params\": {\"x\": \"${not_utf8}\"}}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 6, \"method\": \"ping\", \"params\": {\"x\": \"a${ctrl_z}b\"}}\n"
    "{\"jsonrpc\": \"2.0\", \"id\": 7, \"method\": \"ping\"}\r\n")

execute_process(
    COMMAND "${HOCKET_MCP}" --token-file "${WORK_DIR}/api.json"
    INPUT_FILE "${input}"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    RESULT_VARIABLE result
    TIMEOUT 30)

function(fail message)
    message(FATAL_ERROR "${message}\n--- stdout:\n${out}\n--- stderr:\n${err}")
endfunction()

if(NOT result EQUAL 0)
    fail("hocket-mcp exited with ${result}")
endif()

set(rest "${out}")
set(ids "")

while(NOT rest STREQUAL "")
    string(FIND "${rest}" "\n" end)

    if(end EQUAL -1)
        fail("the last line on stdout doesn't end in a newline")
    endif()

    string(SUBSTRING "${rest}" 0 ${end} line)
    math(EXPR next "${end} + 1")
    string(SUBSTRING "${rest}" ${next} -1 rest)

    string(JSON id ERROR_VARIABLE error GET "${line}" id)

    if(error)
        fail("a line on stdout isn't a JSON-RPC reply: ${line}")
    endif()

    list(APPEND ids "${id}")

    if(id STREQUAL "2" OR id STREQUAL "3" OR id STREQUAL "5" OR id STREQUAL "6")
        string(JSON code ERROR_VARIABLE error GET "${line}" error code)

        if(error)
            fail("request ${id} should get an error: ${line}")
        endif()

        if(id STREQUAL "2" AND NOT code EQUAL -32602)
            fail("a number too big is an argument error (-32602), not ${code}")
        endif()
    endif()
endwhile()

if(NOT ids STREQUAL "1;2;3;4;5;6;7")
    fail("expected replies to requests 1 to 7, in order, not: ${ids}")
endif()
