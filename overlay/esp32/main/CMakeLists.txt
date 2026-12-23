set(GAME_DIR "${CMAKE_CURRENT_LIST_DIR}/../../src")
set(PLATFORM_DIR "${CMAKE_CURRENT_LIST_DIR}/../../platform/esp32")
file(GLOB_RECURSE GAME_SRC "${GAME_DIR}/*.c")
list(FILTER GAME_SRC EXCLUDE REGEX "/platform/(sdl2|win32|gba_easy_draw|esp32/port_bios)\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/strings_ch\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/strings_ch.*inc\\.c$")
list(APPEND GAME_SRC
    "${PLATFORM_DIR}/esp32.c"
    "${PLATFORM_DIR}/port_audio.c"
    "${PLATFORM_DIR}/port_hw.c"
    "${PLATFORM_DIR}/port_mem.c"
    "${PLATFORM_DIR}/port_resources.c"
    "${PLATFORM_DIR}/port_time.c"
)

idf_component_register(
    SRCS ${GAME_SRC}
    INCLUDE_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/../../include"
        "${PLATFORM_DIR}"
        "${GAME_DIR}/platform"
    REQUIRES
        nvs_flash
        fatfs
        wear_levelling
        esp_timer
        esp_driver_uart
        vfs
)
set(DATA_OBJS
    "${CMAKE_CURRENT_LIST_DIR}/../data/mplay_table.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/battle_ai_scripts.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/battle_scripts_1.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/battle_scripts_2.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/event_scripts.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/field_effect_scripts.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/maps.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/map_events.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/mystery_event_script_cmd_table.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/battle_anim_scripts.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/cries.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/contest_ai_scripts.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/multiboot_ereader.o"
    "${CMAKE_CURRENT_LIST_DIR}/../data/multiboot_berry_glitch_fix.o"
)
set_source_files_properties(${DATA_OBJS} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)

# The generated songs_blob.S uses `.incbin "songs.bin"` so it stays portable
# across machines. Put native/sound on the assembler include path.
set(_sound_dir "${CMAKE_CURRENT_LIST_DIR}/../../native/sound")
set(_songs_blob "${_sound_dir}/songs_blob.S")
set_source_files_properties("${_songs_blob}" PROPERTIES
    COMPILE_OPTIONS "-Wa,-I,${_sound_dir}")
target_sources(${COMPONENT_LIB} PRIVATE "${_songs_blob}")
target_sources(${COMPONENT_LIB} PRIVATE ${DATA_OBJS})

target_compile_definitions(${COMPONENT_LIB} PRIVATE PLATFORM_ESP32=1 PORT_LINK_TRANSPORT=1 PORTABLE=1 MODERN=1 UBFIX=1 RENDERER_FAST_DRAW=1)

# Run the game sources through tools/preproc (charmap + INCBIN), like the PC
# and GBA builds do. The launcher is a no-op for platform sources and data
# objects; see esp32/tools/preproc_launcher.py.
set(_esp_root "${CMAKE_CURRENT_LIST_DIR}/../..")
set(_preproc_launcher "${CMAKE_CURRENT_LIST_DIR}/../tools/preproc_launcher.py")
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set_target_properties(${COMPONENT_LIB} PROPERTIES
    C_COMPILER_LAUNCHER "${Python3_EXECUTABLE};${_preproc_launcher};${_esp_root}")
# battle_anim_ground.c writes gBattleAnimArgs[15] although ANIM_ARGS_COUNT is
# 8; -O2 newly diagnoses that as -Werror=array-bounds.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-error=return-type -Wno-error=pointer-sign -Wno-pointer-sign -Wno-error=maybe-uninitialized -Wno-maybe-uninitialized -Wno-unused-const-variable -Wno-format -Wno-parentheses -Wno-error=comment -Wno-error=trigraphs -Wno-trigraphs -Wno-error=array-parameter -Wno-error=unused-value -Wno-unused-value -Wno-error=char-subscripts -Wno-char-subscripts -Wno-error=missing-braces -Wno-missing-braces -Wno-error=array-bounds -Wno-array-bounds)
