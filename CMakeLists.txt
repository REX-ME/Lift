cmake_minimum_required(VERSION 3.31)
project(lift VERSION 0.1.0 LANGUAGES C ASM)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(outDir "${CMAKE_CURRENT_SOURCE_DIR}/build")
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${outDir}")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${outDir}")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${outDir}")
    foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${cfg} "${outDir}")
        set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${cfg} "${outDir}")
        set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${cfg} "${outDir}")
    endforeach()
endif()

find_package(RCM COMPONENTS Target CompilerOptions BuildConfig REQUIRED)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(LIFT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")

rcmGetCompilerOptions(toolCompilerFlags OPTIONS WARN_STRICT UTF8 HIDE_SYMBOLS)

if(WIN32)
    rcmConfigureProfile(liftProf
        DEFINE WIN32_LEAN_AND_MEAN NOGDI NOUSER _CRT_SECURE_NO_WARNINGS
        OPTIONS ${toolCompilerFlags}
    )
else()
    rcmConfigureProfile(liftProf
        OPTIONS ${toolCompilerFlags}
    )
endif()

add_subdirectory(src)

option(_LIFT_BUILD_TESTING "Build tests" OFF)
if(_LIFT_BUILD_TESTING)
    include(CTest)
    add_subdirectory(tests)
endif()
