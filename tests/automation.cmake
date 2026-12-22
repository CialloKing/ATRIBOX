cmake_minimum_required(VERSION 3.25)
string(RANDOM LENGTH 24 suffix)
set(root "${CMAKE_CURRENT_BINARY_DIR}/automation-${suffix}")
if(EXISTS "${root}" OR IS_SYMLINK "${root}")
    message(FATAL_ERROR "Unexpected test directory")
endif()

function(run expected)
    execute_process(COMMAND "${CLI}" --data-dir "${root}" --json ${ARGN}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE response ENCODING UTF-8)
    if(NOT rc EQUAL expected)
        message(FATAL_ERROR "Unexpected result for ${ARGN}: ${rc}")
    endif()
    set(result "${response}" PARENT_SCOPE)
endfunction()

unset(ENV{ATRIBOX_AGENT_TOKEN})
run(0 game add --title "private-${suffix}" --idempotency-key sample)
string(JSON game GET "${result}" data id)
run(0 game add --title "private-${suffix}" --idempotency-key sample)
string(JSON replay GET "${result}" data id)
run(7 game add --title other --idempotency-key sample)
run(0 agent grant --operation game.remove --game "${game}" --yes)
string(JSON token GET "${result}" data token)
set(ENV{ATRIBOX_AGENT_TOKEN} "${token}")
run(0 game remove --id "${game}" --if-revision 1 --dry-run)
string(JSON plan GET "${result}" data plan_id)
run(5 agent approve --id "${plan}" --yes)
run(6 game remove --id "${game}" --if-revision 1 --approval "${plan}" --yes)
unset(ENV{ATRIBOX_AGENT_TOKEN})
run(0 agent audit)
if(NOT replay STREQUAL game OR result MATCHES "${token}|private-${suffix}")
    message(FATAL_ERROR "Duplicate write or unredacted audit")
endif()

# 通知没有回执。关闭输入后只应得到初始化、只读查询和越权拒绝三行协议响应。
file(WRITE "${root}/requests" [=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"game_list","arguments":{"installed":"no","seconds_max":0,"personal_tag":["other"],"personal_mode":"exclude"}}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"game_add","arguments":{"title":"forbidden"}}}
]=])
execute_process(COMMAND "${CLI}" --data-dir "${root}" mcp serve INPUT_FILE "${root}/requests"
                OUTPUT_VARIABLE replies RESULT_VARIABLE rc ENCODING UTF-8 TIMEOUT 10)
string(REGEX MATCHALL "[^\r\n]+" lines "${replies}")
list(LENGTH lines count)
list(GET lines 1 query)
list(GET lines 2 denied)
string(JSON found GET "${query}" result structuredContent data 0 id)
string(JSON code GET "${denied}" result structuredContent error code)
if(NOT rc EQUAL 0 OR NOT count EQUAL 3 OR NOT found STREQUAL game OR NOT code STREQUAL "PERMISSION_DENIED")
    message(FATAL_ERROR "Unexpected MCP response")
endif()
file(REMOVE_RECURSE "${root}")
