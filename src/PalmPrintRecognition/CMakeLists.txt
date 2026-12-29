cmake_minimum_required(VERSION 3.24)

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded)

project(PalmPrintRecognition VERSION 0.10.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Sql)
find_package(OpenCV 5 REQUIRED COMPONENTS core imgproc imgcodecs videoio dnn)

qt_standard_project_setup()

add_library(palmprint_core STATIC
    include/palmprint/capture/camera_capture.h
    src/capture/camera_capture.cpp
    src/capture/frame_quality.cpp
    src/core/app_paths.cpp
    src/core/image_loader.cpp
    src/feature/traditional_features.cpp
    src/feature/deep_embedding.cpp
    src/feature/model_lifecycle.cpp
    src/evaluation/calibration.cpp
    src/evaluation/metrics.cpp
    src/landmark/opencv_dnn_hand_landmark_backend.cpp
    src/landmark/temporal_landmark_filter.cpp
    src/landmark/visualization.cpp
    src/matching/feature_matcher.cpp
    src/preprocess/palm_preprocessor.cpp
    src/quality/registration_quality.cpp
    src/roi/palm_roi_extractor.cpp
    src/service/identity_service.cpp
    src/service/roi_feature_pipeline.cpp
    src/storage/database_manager.cpp
    src/storage/feature_serializer.cpp
)

target_include_directories(palmprint_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Every binary locates resources relative to itself, including after extraction.
if(CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "Use Ninja and one build directory per configuration (see Build.cmd).")
endif()
set(PALMPRINT_ASSET_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/resources" CACHE PATH "Verified course assets")
foreach(item IN ITEMS config/default.ini config/calibration_v0.10.0.json
        models/embedding_model_manifest_v0.10.0.json scripts/samples.json scripts/check-samples.ps1)
    configure_file("${item}" "${CMAKE_CURRENT_BINARY_DIR}/${item}" COPYONLY)
endforeach()
function(copy_verified_asset path expected)
    set(input "${PALMPRINT_ASSET_ROOT}/${path}")
    if(NOT EXISTS "${input}")
        message(FATAL_ERROR "Missing ${path}. Run scripts/prepare-assets.ps1 or set PALMPRINT_ASSET_ROOT.")
    endif()
    file(SHA256 "${input}" actual)
    string(TOUPPER "${actual}" actual)
    if(NOT actual IN_LIST expected)
        message(FATAL_ERROR "SHA-256 mismatch for ${path}")
    endif()
    configure_file("${input}" "${CMAKE_CURRENT_BINARY_DIR}/assets/${path}" COPYONLY)
endfunction()
copy_verified_asset(models/landmark/bundle/hand_detector.tflite 945F713BC23570BD4ED60F848C401DC8EAF95713183D43BA14CF12E467D27A7D)
copy_verified_asset(models/landmark/bundle/hand_landmarks_detector.tflite 6ACDA74AF3FBF40E68265C20C7394B2BAD81A16A481DCD79AD7A081887C3D6B9)
file(READ "scripts/samples.json" samples)
foreach(i RANGE 0 7)
    string(JSON image GET "${samples}" ${i} name)
    string(JSON hash GET "${samples}" ${i} sha256)
    string(JSON other ERROR_VARIABLE missing GET "${samples}" ${i} alternateSha256)
    if(NOT missing)
        list(APPEND hash "${other}")
    endif()
    copy_verified_asset("samples/${image}" "${hash}")
endforeach()

target_link_libraries(palmprint_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Sql
        ${OpenCV_LIBS}
)

add_executable(palmprint_app WIN32
    src/main.cpp
    src/ui/main_window.cpp
)

target_link_libraries(palmprint_app
    PRIVATE
        palmprint_core
        Qt6::Widgets
)

add_executable(palmprint_quality_check tools/quality_check.cpp)
target_link_libraries(palmprint_quality_check PRIVATE palmprint_core)
if(MSVC)
    target_compile_options(palmprint_quality_check PRIVATE /W4 /permissive- /utf-8)
endif()

add_executable(palmprint_evaluate tools/evaluate_main.cpp)
target_link_libraries(palmprint_evaluate PRIVATE palmprint_core Qt6::Core)

set_target_properties(palmprint_app PROPERTIES
    OUTPUT_NAME "PalmPrintRecognition"
)

if(MSVC)
    target_compile_options(palmprint_core PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(palmprint_app PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(palmprint_evaluate PRIVATE /W4 /permissive- /utf-8)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(palmprint_core_tests tests/core_tests.cpp)
    target_link_libraries(palmprint_core_tests PRIVATE palmprint_core)

    if(MSVC)
        target_compile_options(palmprint_core_tests PRIVATE /W4 /permissive- /utf-8)
    endif()

    add_test(NAME palmprint_core_tests COMMAND palmprint_core_tests)
    set_tests_properties(palmprint_core_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
    )

    add_executable(palmprint_storage_service_tests tests/storage_service_tests.cpp)
    target_link_libraries(palmprint_storage_service_tests PRIVATE palmprint_core)
    if(MSVC)
        target_compile_options(palmprint_storage_service_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME palmprint_storage_service_tests COMMAND palmprint_storage_service_tests)
    set_tests_properties(palmprint_storage_service_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
    )

    add_executable(palmprint_evaluation_lifecycle_tests tests/evaluation_lifecycle_tests.cpp)
    target_link_libraries(palmprint_evaluation_lifecycle_tests PRIVATE palmprint_core)
    if(MSVC)
        target_compile_options(palmprint_evaluation_lifecycle_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME palmprint_evaluation_lifecycle_tests COMMAND palmprint_evaluation_lifecycle_tests)
    set_tests_properties(palmprint_evaluation_lifecycle_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
    )

    add_test(NAME palmprint_evaluate_fixture
        COMMAND palmprint_evaluate
            --input ${CMAKE_CURRENT_SOURCE_DIR}/tools/synthetic_evaluation_fixture_v0.10.0.json
            --json-output ${CMAKE_CURRENT_BINARY_DIR}/synthetic-evaluation-summary.json
            --csv-output ${CMAKE_CURRENT_BINARY_DIR}/synthetic-evaluation-summary.csv
    )
    set_tests_properties(palmprint_evaluate_fixture PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
    )

    add_executable(palmprint_gui_smoke_tests
        tests/gui_smoke_tests.cpp
        src/ui/main_window.cpp
    )
    target_link_libraries(palmprint_gui_smoke_tests PRIVATE palmprint_core Qt6::Widgets)
    if(MSVC)
        target_compile_options(palmprint_gui_smoke_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME palmprint_public_samples
        COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass -File
            "${CMAKE_CURRENT_BINARY_DIR}/scripts/check-samples.ps1")
    set_tests_properties(palmprint_public_samples PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
        TIMEOUT 90
    )

    add_test(NAME palmprint_gui_smoke_tests COMMAND palmprint_gui_smoke_tests)
    set_tests_properties(palmprint_gui_smoke_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:$<TARGET_FILE_DIR:opencv_core>"
        TIMEOUT 45
    )
endif()
