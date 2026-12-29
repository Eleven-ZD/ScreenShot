option(SCREENSHOT_FULL "Build local recognition and animated exports" OFF)
if(SCREENSHOT_FULL)
    find_package(Tesseract CONFIG REQUIRED)
    find_package(ZXing CONFIG REQUIRED)
    find_package(GIF REQUIRED)
    find_package(WebP CONFIG REQUIRED)
    if(NOT EXISTS "${SCREENSHOT_TESSDATA}/eng.traineddata" OR
       NOT EXISTS "${SCREENSHOT_TESSDATA}/chi_sim.traineddata")
        message(FATAL_ERROR "Set SCREENSHOT_TESSDATA to the tessdata_fast 4.1.0 eng and chi_sim directory")
    endif()
    target_compile_definitions(ScreenshotCore PUBLIC SCREENSHOT_FULL=1)
    target_link_libraries(ScreenshotCore PUBLIC Tesseract::libtesseract ZXing::ZXing GIF::GIF WebP::webp)
    add_custom_command(TARGET ScreenshotTool POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ScreenshotTool>/tessdata"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SCREENSHOT_TESSDATA}/eng.traineddata" "${SCREENSHOT_TESSDATA}/chi_sim.traineddata"
            "${SCREENSHOT_TESSDATA}/LICENSE" "$<TARGET_FILE_DIR:ScreenshotTool>/tessdata"
        VERBATIM)
endif()
