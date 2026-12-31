find_package(Tesseract CONFIG REQUIRED)
find_package(ZXing CONFIG REQUIRED)
find_package(GIF REQUIRED)
find_package(WebP CONFIG REQUIRED)

if(NOT EXISTS "${SCREENSHOT_TESSDATA}/eng.traineddata" OR
   NOT EXISTS "${SCREENSHOT_TESSDATA}/chi_sim.traineddata")
    message(FATAL_ERROR "Set SCREENSHOT_TESSDATA to the tessdata_fast 4.1.0 eng and chi_sim directory")
endif()

target_link_libraries(ScreenshotCore PUBLIC Tesseract::libtesseract ZXing::ZXing GIF::GIF WebP::webp)

# Stage the local OCR models and redistribution notices next to the executable.
add_custom_command(TARGET ScreenshotTool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ScreenshotTool>/tessdata"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SCREENSHOT_TESSDATA}/eng.traineddata" "${SCREENSHOT_TESSDATA}/chi_sim.traineddata"
        "${SCREENSHOT_TESSDATA}/LICENSE" "$<TARGET_FILE_DIR:ScreenshotTool>/tessdata"
    VERBATIM)
set(dependency_licenses "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
foreach(dependency IN ITEMS giflib leptonica libjpeg-turbo liblzma libpng libspng libwebp
                             nu-book-zxing-cpp openjpeg tesseract tiff zlib)
    if(EXISTS "${dependency_licenses}/${dependency}/copyright")
        add_custom_command(TARGET ScreenshotTool POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ScreenshotTool>/licenses"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${dependency_licenses}/${dependency}/copyright"
                "$<TARGET_FILE_DIR:ScreenshotTool>/licenses/${dependency}.txt"
            VERBATIM)
    endif()
endforeach()
