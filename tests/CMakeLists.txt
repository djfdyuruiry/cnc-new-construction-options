add_custom_target(tests)
add_dependencies(tests test_miscasm test_face test_rect test_fading test_lcw test_xordelta test_irandom test_fatpixel test_tobuff test_drawline test_putpixel test_drawbuff test_legacy_heap test_serialport)

# Legacy binary save decoder: self-contained (stdlib + nlohmann/json only),
# no game/common linkage so it can run on any host.
add_executable(test_legacy_heap legacy_heap_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp)
target_include_directories(test_legacy_heap PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_heap PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
target_link_libraries(test_legacy_heap PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_heap COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_heap>)

# TD95 binary -> SaveGame_v1 JSON converter against the genuine fixture.
add_executable(test_legacy_converter legacy_converter_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp
    ../tiberiandawn/legacy-save-parser/legacy_converter.cpp)
target_include_directories(test_legacy_converter PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_converter PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
# The standalone TD build defines MEGAMAPS (128-wide grid); the converter
# remaps legacy 64-wide cell numbers under it.
target_compile_definitions(test_legacy_converter PRIVATE MEGAMAPS)
target_link_libraries(test_legacy_converter PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_converter COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_converter> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/savegame.823)

# Retail (unpatched) TD95 save: non-empty Anims/Bullets heaps, 60-byte
# BulletClass blocks (see legacy_converter_retail_test.cpp).
add_executable(test_legacy_converter_retail legacy_converter_retail_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp
    ../tiberiandawn/legacy-save-parser/legacy_converter.cpp)
target_include_directories(test_legacy_converter_retail PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_converter_retail PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
target_compile_definitions(test_legacy_converter_retail PRIVATE MEGAMAPS)
target_link_libraries(test_legacy_converter_retail PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_converter_retail COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_converter_retail> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/savegame.000)

# Remaster Collection DLL save -> SaveGame_v1 JSON converter against the
# genuine siphoned fixture (DLL prologue + 64-wide body). REMASTER_BUILD
# selects the Remaster schema dataset in legacy_converter.cpp.
add_executable(test_legacy_converter_remaster legacy_converter_remaster_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp
    ../tiberiandawn/legacy-save-parser/legacy_converter.cpp)
target_include_directories(test_legacy_converter_remaster PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_converter_remaster PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
target_compile_definitions(test_legacy_converter_remaster PRIVATE REMASTER_BUILD)
target_link_libraries(test_legacy_converter_remaster PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_converter_remaster COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_converter_remaster> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/remaster_savegame_nod13c.sav)

# Header-only legacy read (load-dialog path), once per flavour: good fixture
# plus a wrong-flavour fixture that must be refused on version mismatch.
add_executable(test_legacy_header legacy_header_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_header.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp
    ../tiberiandawn/legacy-save-parser/legacy_converter.cpp)
target_include_directories(test_legacy_header PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_header PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
target_link_libraries(test_legacy_header PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_header COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_header>
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/savegame.823
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/remaster_savegame_nod13c.sav)

add_executable(test_legacy_header_remaster legacy_header_test.cpp
    ../tiberiandawn/legacy-save-parser/legacy_header.cpp
    ../tiberiandawn/legacy-save-parser/legacy_schema.cpp
    ../tiberiandawn/legacy-save-parser/legacy_cursor.cpp
    ../tiberiandawn/legacy-save-parser/legacy_heap_reader.cpp
    ../tiberiandawn/legacy-save-parser/legacy_converter.cpp)
target_include_directories(test_legacy_header_remaster PRIVATE .. ../tiberiandawn)
target_compile_definitions(test_legacy_header_remaster PRIVATE LEGACY_SAVE_PARSER_NO_TYPE_CONVERTER)
target_compile_definitions(test_legacy_header_remaster PRIVATE REMASTER_BUILD)
target_link_libraries(test_legacy_header_remaster PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME legacy_header_remaster COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_legacy_header_remaster>
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/remaster_savegame_nod13c.sav
    ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/savegame.823)

if(MSVC)
    # The generated schema headers contain multi-thousand-line static
    # initializers that exceed cl.exe's default compiler heap (C1060).
    set_source_files_properties(
        legacy_converter_test.cpp
        legacy_converter_retail_test.cpp
        legacy_converter_remaster_test.cpp
        legacy_header_test.cpp
        ../tiberiandawn/legacy-save-parser/legacy_converter.cpp
        ../tiberiandawn/legacy-save-parser/legacy_header.cpp
        PROPERTIES COMPILE_OPTIONS /Zm1024)
endif()

add_executable(test_miscasm miscasm.cpp)
target_include_directories(test_miscasm PUBLIC .. ../common)
target_compile_definitions(test_miscasm PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_miscasm PUBLIC common ${STATIC_LIBS})
add_test(NAME miscasm COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_miscasm>)

add_executable(test_face face.cpp)
target_include_directories(test_face PUBLIC .. ../common)
target_compile_definitions(test_face PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_face PUBLIC common ${STATIC_LIBS})
add_test(NAME face COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_face>)

add_executable(test_rect rect.cpp)
target_include_directories(test_rect PUBLIC .. ../common)
target_compile_definitions(test_rect PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_rect PUBLIC common ${STATIC_LIBS})
add_test(NAME rect COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_rect>)

add_executable(test_fading fading.cpp)
target_include_directories(test_fading PUBLIC .. ../common)
target_compile_definitions(test_fading PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_fading PUBLIC common ${STATIC_LIBS})
add_test(NAME fading COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_fading>)

add_executable(test_lcw lcw.cpp)
target_include_directories(test_lcw PUBLIC .. ../common)
target_compile_definitions(test_lcw PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_lcw PUBLIC common ${STATIC_LIBS})
add_test(NAME lcw COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_lcw>)

add_executable(test_xordelta xordelta.cpp)
target_include_directories(test_xordelta PUBLIC .. ../common)
target_compile_definitions(test_xordelta PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_xordelta PUBLIC common ${STATIC_LIBS})
add_test(NAME xordelta COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_xordelta>)

add_executable(test_irandom irandom.cpp)
target_include_directories(test_irandom PUBLIC .. ../common)
target_compile_definitions(test_irandom PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_irandom PUBLIC common ${STATIC_LIBS})
add_test(NAME irandom COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_irandom>)

add_executable(test_serialport serialport.cpp)
target_include_directories(test_serialport PUBLIC .. ../common)
target_compile_definitions(test_serialport PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_serialport PUBLIC common ${STATIC_LIBS})
add_test(NAME serialport COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_serialport>)

add_executable(test_fatpixel fatpixel.cpp)
target_include_directories(test_fatpixel PUBLIC .. ../common)
target_compile_definitions(test_fatpixel PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_fatpixel PUBLIC commonv ${STATIC_LIBS})
add_test(NAME fatpixel COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_fatpixel>)

add_executable(test_tobuff tobuff.cpp)
target_include_directories(test_tobuff PUBLIC .. ../common)
target_compile_definitions(test_tobuff PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_tobuff PUBLIC commonv ${STATIC_LIBS})
add_test(NAME tobuff COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_tobuff>)

add_executable(test_drawline drawline.cpp)
target_include_directories(test_drawline PUBLIC .. ../common)
target_compile_definitions(test_drawline PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_drawline PUBLIC commonv ${STATIC_LIBS})
add_test(NAME drawline COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_drawline>)

add_executable(test_putpixel putpixel.cpp)
target_include_directories(test_putpixel PUBLIC .. ../common)
target_compile_definitions(test_putpixel PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_putpixel PUBLIC commonv ${STATIC_LIBS})
add_test(NAME putpixel COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_putpixel>)

add_executable(test_drawbuff drawbuff.cpp)
target_include_directories(test_drawbuff PUBLIC .. ../common)
target_compile_definitions(test_drawbuff PUBLIC TRUE_FALSE_DEFINED ENGLISH $<$<CONFIG:Debug>:_DEBUG> _WINDOWS _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE WINSOCK_IPX)
target_link_libraries(test_drawbuff PUBLIC commonv ${STATIC_LIBS})
add_test(NAME drawbuff COMMAND ${TARGET_SYSTEM_EMULATOR} $<TARGET_FILE:test_drawbuff>)
