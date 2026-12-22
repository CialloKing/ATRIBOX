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

string(FIND "${operations}" "\"game.launch\"" position)
if(position EQUAL -1)
    message(FATAL_ERROR "Missing direct game launch operation")
endif()

execute_process(COMMAND "${CLI}" schema show --operation game.launch --json
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
string(JSON preset_type GET "${output}" data input_schema properties preset type)
string(JSON digest_type GET "${output}" data input_schema properties preset_review type)
if(NOT rc EQUAL 0 OR NOT preset_type STREQUAL "string" OR NOT digest_type STREQUAL "string" OR diagnostics)
    message(FATAL_ERROR "Invalid game launch schema: ${output} ${diagnostics}")
endif()

if(WIN32)
    foreach(operation IN ITEMS preset.list preset.show preset.import preset.trust preset.revoke preset.default
                               preset.remove)
        string(FIND "${operations}" "\"${operation}\"" position)
        if(position EQUAL -1)
            message(FATAL_ERROR "Missing launch preset operation ${operation}")
        endif()
    endforeach()

    execute_process(COMMAND "${CLI}" schema show --operation preset.trust --json
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON permission GET "${output}" data permission)
    string(JSON review_type GET "${output}" data input_schema properties review type)
    if(NOT rc EQUAL 0 OR NOT permission STREQUAL "owner" OR NOT review_type STREQUAL "string" OR diagnostics)
        message(FATAL_ERROR "Unsafe preset trust schema: ${output} ${diagnostics}")
    endif()

    string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef suffix)
    set(root "${CMAKE_CURRENT_BINARY_DIR}/preset-cli-${suffix}")
    if(EXISTS "${root}")
        message(FATAL_ERROR "Unexpected preset test directory: ${root}")
    endif()
    file(MAKE_DIRECTORY "${root}")
    file(WRITE "${root}/game.exe" "controlled CLI fixture")
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json game add --title preset-fixture
                            --executable "${root}/game.exe"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    if(NOT rc EQUAL 0 OR diagnostics)
        message(FATAL_ERROR "Could not create isolated preset profile: ${output} ${diagnostics}")
    endif()
    string(JSON installation GET "${output}" data editions 0 installations 0 id)
    string(JSON revision GET "${output}" data revision)

    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset list
                            --installation "${installation}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON preset_count LENGTH "${output}" data presets)
    if(NOT rc EQUAL 0 OR NOT preset_count EQUAL 0 OR diagnostics)
        message(FATAL_ERROR "Preset list was routed incorrectly: ${output} ${diagnostics}")
    endif()
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset show
                            --installation "${installation}" --id direct
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON direct_id GET "${output}" data id)
    if(NOT rc EQUAL 0 OR NOT direct_id STREQUAL "direct" OR diagnostics)
        message(FATAL_ERROR "Preset show was routed incorrectly: ${output} ${diagnostics}")
    endif()

    file(WRITE "${root}/preset.json" [=[{"name":"CLI preset"}]=])
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset import
                            --installation "${installation}" --if-revision "${revision}" --file "${root}/preset.json"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON preset_id GET "${output}" data id)
    string(JSON revision GET "${output}" data revision)
    if(NOT rc EQUAL 0 OR preset_id STREQUAL "" OR diagnostics)
        message(FATAL_ERROR "Preset import failed: ${output} ${diagnostics}")
    endif()
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset list
                            --installation "${installation}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON preset_count LENGTH "${output}" data presets)
    if(NOT rc EQUAL 0 OR NOT preset_count EQUAL 1 OR diagnostics)
        message(FATAL_ERROR "Imported preset was not listed: ${output} ${diagnostics}")
    endif()
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset show
                            --installation "${installation}" --id "${preset_id}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON review GET "${output}" data review)
    string(JSON trusted GET "${output}" data trusted)
    if(NOT rc EQUAL 0 OR trusted OR review STREQUAL "" OR diagnostics)
        message(FATAL_ERROR "Imported preset review is invalid: ${output} ${diagnostics}")
    endif()
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset trust
                            --installation "${installation}" --if-revision "${revision}" --id "${preset_id}"
                            --review "${review}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    string(JSON code GET "${output}" error code)
    if(NOT rc EQUAL 6 OR NOT code STREQUAL "CONFIRMATION_REQUIRED" OR diagnostics)
        message(FATAL_ERROR "Preset trust did not require explicit confirmation: ${output} ${diagnostics}")
    endif()
    execute_process(COMMAND "${CLI}" --data-dir "${root}/profile" --json preset trust
                            --installation "${installation}" --if-revision "${revision}" --id "${preset_id}"
                            --review "${review}" --yes
        RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
    if(NOT rc EQUAL 0 OR diagnostics)
        message(FATAL_ERROR "Confirmed preset trust failed: ${output} ${diagnostics}")
    endif()
    file(REMOVE_RECURSE "${root}")
endif()

execute_process(COMMAND "${CLI}" game add --json
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE diagnostics ENCODING UTF-8)
string(JSON code GET "${output}" error code)
if(NOT rc EQUAL 2 OR NOT code STREQUAL "INVALID_ARGUMENT" OR diagnostics)
    message(FATAL_ERROR "Invalid argument error: ${output} ${diagnostics}")
endif()
