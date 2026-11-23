cmake_minimum_required(VERSION 3.16)
cmake_minimum_required(VERSION 3.16)
project(ChaharToranj LANGUAGES CXX)

add_library(tichu_core
    src/types.cpp
    src/cards.cpp
    src/move_generation.cpp
    src/game_event.cpp
    src/game_state.cpp
    src/player.cpp
    src/game.cpp
)

target_include_directories(tichu_core PUBLIC include)
target_compile_features(tichu_core PUBLIC cxx_std_17)

add_library(tichu_ai ai/move_features.cpp ai/move_model.cpp ai/lookahead_policy.cpp)
target_include_directories(tichu_ai PUBLIC ai)
target_link_libraries(tichu_ai PUBLIC tichu_core)
find_package(Threads REQUIRED)
add_executable(TichuAI training/arena.cpp)
target_link_libraries(TichuAI PRIVATE tichu_ai Threads::Threads)

add_executable(Tichu src/main.cpp)
set_target_properties(Tichu PROPERTIES OUTPUT_NAME ChaharToranjConsole)
target_link_libraries(Tichu PRIVATE tichu_ai)
target_compile_definitions(Tichu PRIVATE "$<$<CONFIG:RelWithDebInfo>:TICHU_PROFILE_BUILD>")

option(TICHU_BUILD_GUI "Build the mouse-playable Windows table" ${WIN32})
if(WIN32 AND TICHU_BUILD_GUI)
    enable_language(RC)
    cmake_policy(PUSH)
    if(POLICY CMP0112)
        cmake_policy(SET CMP0112 NEW)
    endif()
    add_executable(ChaharToranj WIN32 gui/main.cpp gui/bot_catalog.cpp gui/bomb_control.cpp gui/table_window.cpp gui/table_painter.cpp gui/table.rc)
    add_custom_target(TichuTable DEPENDS ChaharToranj)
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
    target_link_libraries(ChaharToranj PRIVATE tichu_ai gdiplus ole32 shell32)
    set(table_model "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
    set(champion_dir "${CMAKE_CURRENT_SOURCE_DIR}/models/champions")
    file(GENERATE OUTPUT "$<TARGET_FILE_DIR:ChaharToranj>/champions.source" CONTENT "${champion_dir}\n")
    set(pack_champions ${CMAKE_COMMAND} "-Dsource=${champion_dir}" "-Ddestination=$<TARGET_FILE_DIR:ChaharToranj>/champions"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_champions.cmake")
    if(POLICY CMP0112)
        add_custom_target(TichuTableModels COMMAND ${pack_champions} VERBATIM)
        add_dependencies(ChaharToranj TichuTableModels)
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
    target_link_options(Tichu PRIVATE "$<$<CONFIG:RelWithDebInfo>:/PROFILE>")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(TichuTests tests/rules_tests.cpp)
    target_link_libraries(TichuTests PRIVATE tichu_core)
    add_test(NAME TichuRules COMMAND TichuTests)
    add_executable(TichuHistoryTests tests/history_tests.cpp)
    target_link_libraries(TichuHistoryTests PRIVATE tichu_core)
    add_test(NAME TichuHistory COMMAND TichuHistoryTests)
    add_executable(TichuControllerTests tests/controller_tests.cpp)
    target_link_libraries(TichuControllerTests PRIVATE tichu_core)
    add_test(NAME TichuControllers COMMAND TichuControllerTests)
    add_executable(TichuMoveTests tests/move_ai_tests.cpp)
    target_link_libraries(TichuMoveTests PRIVATE tichu_ai)
    add_test(NAME TichuMoveAI COMMAND TichuMoveTests "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME TichuTrainingArena COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/training_smoke.py" "$<TARGET_FILE:TichuAI>"
            "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin" "$<TARGET_FILE:TichuMoveTests>")
        add_test(NAME TichuTrainingLayers COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/training_layers.py" "$<TARGET_FILE:TichuMoveTests>"
            "$<TARGET_FILE:TichuAI>" "${CMAKE_CURRENT_SOURCE_DIR}/models/move-v1.bin")
        set_tests_properties(TichuTrainingLayers PROPERTIES SKIP_RETURN_CODE 77)
        add_executable(TichuCatalogTests tests/bot_catalog_tests.cpp gui/bot_catalog.cpp gui/bomb_control.cpp)
        target_include_directories(TichuCatalogTests PRIVATE gui)
        target_link_libraries(TichuCatalogTests PRIVATE tichu_ai)
        add_test(NAME TichuWidthChampions COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/champions_test.py" "$<TARGET_FILE:TichuCatalogTests>")
    endif()
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT tichu_ipo_supported OUTPUT tichu_ipo_error LANGUAGES CXX)
if(tichu_ipo_supported)
    foreach(tichu_target tichu_core tichu_ai TichuAI Tichu TichuTests TichuHistoryTests)
        if(TARGET ${tichu_target})
            set_target_properties(${tichu_target} PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
                INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE
            )
        endif()
    endforeach()
    message(STATUS "IPO/LTO enabled for Release and RelWithDebInfo")
else()
    message(WARNING "IPO/LTO is unavailable: ${tichu_ipo_error}")
endif()
