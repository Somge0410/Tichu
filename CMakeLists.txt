cmake_minimum_required(VERSION 3.16)
cmake_minimum_required(VERSION 3.16)
project(ChaharToranj LANGUAGES CXX)

add_library(toranj_core
    src/types.cpp
    src/cards.cpp
    src/move_generation.cpp
    src/game_event.cpp
    src/game_state.cpp
    src/player.cpp
    src/game.cpp
)

target_include_directories(toranj_core PUBLIC include)
target_compile_features(toranj_core PUBLIC cxx_std_17)

add_library(toranj_ai ai/move_features.cpp ai/move_model.cpp ai/move_kernel_avx2.cpp ai/lookahead_policy.cpp)
# Only the network kernel uses AVX2 and FMA. The engine checks the CPU before calling it and otherwise
# keeps the portable path, so the programs still run on processors without AVX2.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|x64)$")
    if(MSVC)
        set_source_files_properties(ai/move_kernel_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(ai/move_kernel_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
    endif()
endif()
target_include_directories(toranj_ai PUBLIC ai)
target_link_libraries(toranj_ai PUBLIC toranj_core)
find_package(Threads REQUIRED)
add_executable(ToranjAI training/arena.cpp)
target_link_libraries(ToranjAI PRIVATE toranj_ai Threads::Threads)

add_executable(ChaharToranjConsole src/main.cpp)
target_link_libraries(ChaharToranjConsole PRIVATE toranj_ai)
target_compile_definitions(ChaharToranjConsole PRIVATE "$<$<CONFIG:RelWithDebInfo>:TORANJ_PROFILE_BUILD>")

option(TORANJ_BUILD_GUI "Build the mouse-playable Windows table" ${WIN32})
if(WIN32 AND TORANJ_BUILD_GUI)
    enable_language(RC)
    cmake_policy(PUSH)
    if(POLICY CMP0112)
        cmake_policy(SET CMP0112 NEW)
    endif()
    add_executable(ChaharToranj WIN32 gui/main.cpp gui/bot_catalog.cpp gui/bomb_control.cpp gui/player_rating.cpp gui/table_window.cpp gui/table_painter.cpp gui/call_sound.cpp gui/table.rc)
    # The Windows resource compiler reports included headers but omits embedded image dependencies.
    set(table_artwork azhdaha.ico azhdaha.png court-jacks.png court-queens.png court-kings.png simurgh.png saluki.png cypress.png
        carpet.jpg illuminated-paper.jpg floral-divider.png suit-ornaments.jpg
        cyrus-emblem.png darius-emblem.png xerxes-emblem.png)
    list(TRANSFORM table_artwork PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/gui/assets/")
    set_property(SOURCE gui/table.rc APPEND PROPERTY OBJECT_DEPENDS "${table_artwork}")
    target_compile_definitions(ChaharToranj PRIVATE NOMINMAX UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(ChaharToranj PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    endif()
    target_include_directories(ChaharToranj PRIVATE gui)
    target_link_libraries(ChaharToranj PRIVATE toranj_ai gdiplus ole32 shell32 winmm)
    set(table_model "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
    set(champion_dir "${CMAKE_CURRENT_SOURCE_DIR}/models/champions")
    file(GENERATE OUTPUT "$<TARGET_FILE_DIR:ChaharToranj>/champions.source" CONTENT "${champion_dir}\n")
    set(pack_champions ${CMAKE_COMMAND} "-Dsource=${champion_dir}" "-Ddestination=$<TARGET_FILE_DIR:ChaharToranj>/champions"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_champions.cmake")
    if(POLICY CMP0112)
        add_custom_target(ToranjTableModels COMMAND ${pack_champions} VERBATIM)
        add_dependencies(ChaharToranj ToranjTableModels)
    else()
        add_custom_command(TARGET ChaharToranj POST_BUILD COMMAND ${pack_champions} VERBATIM)
    endif()
    set_property(TARGET ChaharToranj APPEND PROPERTY LINK_DEPENDS "${table_model}")
    add_custom_command(TARGET ChaharToranj POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${table_model}" "$<TARGET_FILE_DIR:ChaharToranj>/move-model.bin"
        VERBATIM)
    cmake_policy(POP)
endif()

if(MSVC)
    target_link_options(ChaharToranjConsole PRIVATE "$<$<CONFIG:RelWithDebInfo>:/PROFILE>")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(ToranjTests tests/rules_tests.cpp)
    target_link_libraries(ToranjTests PRIVATE toranj_core)
    add_test(NAME ToranjRules COMMAND ToranjTests)
    add_executable(ToranjHistoryTests tests/history_tests.cpp)
    target_link_libraries(ToranjHistoryTests PRIVATE toranj_core)
    add_test(NAME ToranjHistory COMMAND ToranjHistoryTests)
    add_executable(ToranjControllerTests tests/controller_tests.cpp)
    target_link_libraries(ToranjControllerTests PRIVATE toranj_core)
    add_test(NAME ToranjControllers COMMAND ToranjControllerTests)
    add_executable(ToranjMoveTests tests/move_ai_tests.cpp)
    target_link_libraries(ToranjMoveTests PRIVATE toranj_ai)
    add_test(NAME ToranjMoveAI COMMAND ToranjMoveTests "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
    if(WIN32 AND TORANJ_BUILD_GUI)
        add_executable(ToranjSoundTests tests/call_sound_tests.cpp gui/call_sound.cpp)
        target_include_directories(ToranjSoundTests PRIVATE gui)
        target_compile_features(ToranjSoundTests PRIVATE cxx_std_17)
        target_link_libraries(ToranjSoundTests PRIVATE winmm)
        add_test(NAME ToranjCallSounds COMMAND ToranjSoundTests)
    endif()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME ToranjTrainingArena COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/training_smoke.py" "$<TARGET_FILE:ToranjAI>"
            "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin" "$<TARGET_FILE:ToranjMoveTests>")
        add_test(NAME ToranjTrainingLayers COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/training_layers.py" "$<TARGET_FILE:ToranjMoveTests>"
            "$<TARGET_FILE:ToranjAI>" "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
        set_tests_properties(ToranjTrainingLayers PROPERTIES SKIP_RETURN_CODE 77)
        add_test(NAME ToranjSelfPlay COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/selfplay_test.py" "$<TARGET_FILE:ToranjAI>"
            "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
        set_tests_properties(ToranjSelfPlay PROPERTIES SKIP_RETURN_CODE 77)
        add_executable(ToranjCatalogTests tests/bot_catalog_tests.cpp gui/bot_catalog.cpp gui/bomb_control.cpp
            gui/player_rating.cpp)
        target_include_directories(ToranjCatalogTests PRIVATE gui)
        target_link_libraries(ToranjCatalogTests PRIVATE toranj_ai)
        add_test(NAME ToranjWidthChampions COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/champions_test.py" "$<TARGET_FILE:ToranjCatalogTests>")
    endif()
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT toranj_ipo_supported OUTPUT toranj_ipo_error LANGUAGES CXX)
if(toranj_ipo_supported)
    foreach(toranj_target toranj_core toranj_ai ToranjAI ChaharToranjConsole ToranjTests ToranjHistoryTests)
        if(TARGET ${toranj_target})
            set_target_properties(${toranj_target} PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
                INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE
            )
        endif()
    endforeach()
    message(STATUS "IPO/LTO enabled for Release and RelWithDebInfo")
else()
    message(WARNING "IPO/LTO is unavailable: ${toranj_ipo_error}")
endif()
