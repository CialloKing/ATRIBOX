# 仅检查协议和返回码。业务规则由统一应用接口的生命周期测试覆盖。
execute_process(COMMAND "${CLI}" agent capabilities --json
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
string(JSON version GET "${output}" schema_version)
string(JSON operations GET "${output}" data operations)
if(NOT rc EQUAL 0 OR NOT version EQUAL 1 OR NOT operations MATCHES "game.add" OR diagnostics)
    message(FATAL_ERROR "Invalid capabilities result: ${output} ${diagnostics}")
endif()
foreach(operation IN ITEMS save.restore save.recover)
    string(FIND "${operations}" "\"${operation}\"" position)
    if((WIN32 AND position EQUAL -1) OR (NOT WIN32 AND NOT position EQUAL -1))
        message(FATAL_ERROR "Unexpected platform support for ${operation}")
    endif()
endforeach()

execute_process(COMMAND "${CLI}" game add --json
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
string(JSON code GET "${output}" error code)
if(NOT rc EQUAL 2 OR NOT code STREQUAL "INVALID_ARGUMENT" OR diagnostics)
    message(FATAL_ERROR "Invalid argument error: ${output} ${diagnostics}")
endif()
