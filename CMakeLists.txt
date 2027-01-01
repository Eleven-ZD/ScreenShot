cmake_minimum_required(VERSION 3.25)
project(ScreenshotTool LANGUAGES CXX RC)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "ScreenshotTool requires Windows and MSVC")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(ScreenshotCore STATIC)
target_compile_features(ScreenshotCore PUBLIC cxx_std_20)
target_compile_definitions(ScreenshotCore PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(ScreenshotCore PRIVATE /utf-8 /W4 /permissive- /EHsc /MP)
target_include_directories(ScreenshotCore PUBLIC src)
target_sources(ScreenshotCore PRIVATE
    src/app/CaptureMetrics.cpp
    src/app/CaptureSession.cpp
    src/app/LiveCaptureSession.cpp
    src/app/Settings.cpp
    src/capture/DesktopTopology.cpp
    src/capture/ElementHitTest.cpp
    src/capture/LiveCapture.cpp
    src/capture/ScreenCapture.cpp
    src/core/Geometry.cpp
    src/editor/AnnotationDocument.cpp
    src/editor/SelectionInteraction.cpp
    src/editor/SelectionMask.cpp
    src/graphics/GraphicsWorker.cpp
    src/graphics/ImageRenderer.cpp
    src/io/AtomicFile.cpp
    src/io/ClipboardImage.cpp
    src/io/ImageExport.cpp
    src/recognition/RecognitionService.cpp
    src/recording/AnimationExport.cpp
    src/recording/Mp4Writer.cpp
    src/recording/RecordingClock.cpp
    src/recording/RecordingSession.cpp
    src/recording/WasapiCapture.cpp
    src/scroll/ScrollCaptureSession.cpp
    src/scroll/ScrollStitcher.cpp
    src/scroll/ScrollTileStore.cpp
    src/ui/AnnotationToolbar.cpp
    src/ui/AppWindowStyle.cpp
    src/ui/CaptureUiLayout.cpp
    src/ui/ContextMenu.cpp
    src/ui/ToolbarIcons.cpp
    src/ui/PinContent.cpp
    src/ui/PinHistory.cpp
    src/ui/PinWindow.cpp
    src/ui/RecognitionWindow.cpp
    src/ui/LiveCaptureControls.cpp
    src/ui/RecordingPreview.cpp
    src/ui/SettingsWindow.cpp
    src/ui/SelectionOverlay.cpp
)
target_link_libraries(ScreenshotCore PUBLIC
    windowsapp ole32 shell32 user32 gdi32 uuid comctl32 comdlg32 dwmapi shcore imm32 uiautomationcore
    d3d11 dxgi dxguid d2d1 dwrite dcomp windowscodecs shlwapi mfplat mfreadwrite mfuuid mf ksuser
)

add_executable(ScreenshotTool WIN32
    src/app/Main.cpp
    src/app/TrayApp.cpp
    src/app/Resources.rc
)
target_link_libraries(ScreenshotTool PRIVATE ScreenshotCore)
target_compile_options(ScreenshotTool PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/EHsc>")
target_include_directories(ScreenshotTool PRIVATE src/app)
target_link_options(ScreenshotTool PRIVATE /MANIFEST:NO)

include(cmake/Phase2Dependencies.cmake)

add_custom_command(TARGET ScreenshotTool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ScreenshotTool>/licenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/src/app/assets/lucide/LICENSE"
        "$<TARGET_FILE_DIR:ScreenshotTool>/licenses/lucide.txt"
    VERBATIM)

include(CTest)
if(BUILD_TESTING)
    add_executable(Phase1Tests tests/Phase1Tests.cpp)
    target_compile_options(Phase1Tests PRIVATE /utf-8 /W4 /permissive- /EHsc)
    target_link_libraries(Phase1Tests PRIVATE ScreenshotCore)
    foreach(test_name IN ITEMS
        SettingsDefaults SettingsRoundTrip SettingsUpgrade StableAnnotationRevision CrossMonitorCrop StaleCaptureResult AnnotationHistory
        PngAlphaRoundTrip JpegFlattensAlpha ExportKeepsOriginalOnFailure PinCropOwnsOnlySelectedPixels CaptureP95
    )
        add_test(NAME ${test_name} COMMAND Phase1Tests ${test_name})
    endforeach()

    add_executable(Phase2Tests
        tests/Phase2SelectionTests.cpp
        tests/Phase2PinTests.cpp
        tests/Phase2RecognitionTests.cpp
        tests/Phase2LiveCaptureTests.cpp
        tests/Phase2ScrollTests.cpp
        tests/Phase2RecordingTests.cpp
    )
    target_compile_options(Phase2Tests PRIVATE /utf-8 /W4 /permissive- /EHsc /MP)
    target_link_libraries(Phase2Tests PRIVATE ScreenshotCore WebP::webpdemux)
    # OCR fixtures load the language models staged next to the application.
    add_dependencies(Phase2Tests ScreenshotTool)

    set(phase2_tests
        SelectionMaskUnion SelectionDraftUndo RepeatRegionAndKeyboardNudge AnnotationEditsPreserveHistory SelectionPathEvenOdd MaskRebase ElementHitStale
        PinClipboardTypes PinQuarterTurn PinRestoreOrder PinHistoryBudget
        RecognitionCancelled LiveRegionValidation LiveQueueBackpressure LiveTerminalOnce LiveModeCancelRestoresDocument
        ScrollVerticalOverlap ScrollHorizontalOverlap ScrollBidirectional ScrollRepeatedPattern ScrollFixedHeader ScrollPartialFailure LongPngRowExport
        RecordingClockMonotonic RecordingAudioGap VideoEvenDimensions RecorderStopFinalize Mp4SyntheticRoundTrip
        OcrFixture OcrMultilineFixture OcrMissingData QrRoundTrip AnimationRoundTrip VideoExportCancellation
    )
    foreach(test_name IN LISTS phase2_tests)
        add_test(NAME ${test_name} COMMAND Phase2Tests ${test_name})
    endforeach()

    add_executable(Phase3Tests tests/Phase3CaptureUiLayoutTests.cpp)
    target_compile_options(Phase3Tests PRIVATE /utf-8 /W4 /permissive- /EHsc)
    target_link_libraries(Phase3Tests PRIVATE ScreenshotCore)
    foreach(test_name IN ITEMS CapturePanelsStayInWorkArea ToolbarOverflowPreservesActions ResizeHitRespectsDpi ToolbarParameterRowFits ToolbarMovePreservesControls
                               ToolbarTracksSelectionAtDisplayEdges)
        add_test(NAME ${test_name} COMMAND Phase3Tests ${test_name})
    endforeach()
endif()
