/**
* @file GImageHelperFunctions.cpp
 */

/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

#include "GImageHelperFunctions.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <print>
#include <ranges>
#include <string>
#include <system_error>

namespace Gem::Geneva::MonaLisa {

namespace {

/** @brief The size of a PNG image after the transformations to 8-bit RGB */
struct PngLayout {
    int width = 0;            ///< The width in pixels
    int height = 0;           ///< The height in pixels
    std::size_t rowbytes = 0; ///< The bytes of one row as libpng delivers it
};

/******************************************************************************/
/**
 * Reads the header of the PNG file @p fp into @p png_ptr / @p info_ptr and asks libpng for 8-bit RGB
 * without alpha. libpng reports an error by a longjmp to the setjmp here, so this function creates
 * and changes no object of its own after the setjmp.
 *
 * @param png_ptr The read structure
 * @param info_ptr The info structure
 * @param fp The open PNG file
 * @param layout The size of the image as it will be read
 * @return Whether the header could be read
 */
bool readPngLayout(png_structp png_ptr, png_infop info_ptr, std::FILE *fp, PngLayout &layout) {
    // NOLINTNEXTLINE(modernize-avoid-setjmp-longjmp): libpng reports its errors by longjmp
    if(setjmp(png_jmpbuf(png_ptr))) {
        return false;
    }

    png_init_io(png_ptr, fp);
    png_read_info(png_ptr, info_ptr);

    const png_byte color_type = png_get_color_type(png_ptr, info_ptr);
    const png_byte bit_depth = png_get_bit_depth(png_ptr, info_ptr);

    // Convert to 8 bits per channel if necessary
    if(bit_depth == 16) {
        png_set_strip_16(png_ptr);
    }
    if(color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(png_ptr);
    }
    if(color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) {
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    }
    if(png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) {
        png_set_tRNS_to_alpha(png_ptr);
    }
    if(color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png_ptr);
    }
    // If RGBA, remove the alpha channel (we only want RGB)
    if(color_type == PNG_COLOR_TYPE_RGBA) {
        png_set_strip_alpha(png_ptr);
    }

    // Update the info struct after transformations
    png_read_update_info(png_ptr, info_ptr);

    // The bytes per row are kept as the size_t libpng returns: narrowed to int they would be
    // truncated for a very wide image
    layout = PngLayout{
        .width = static_cast<int>(png_get_image_width(png_ptr, info_ptr)),
        .height = static_cast<int>(png_get_image_height(png_ptr, info_ptr)),
        .rowbytes = png_get_rowbytes(png_ptr, info_ptr)
    };
    return true;
}

/******************************************************************************/
/**
 * Reads the image rows of @p png_ptr into the rows @p row_pointers point to. libpng reports an
 * error by a longjmp to the setjmp here; the buffers belong to the caller, so the jump skips no
 * destructor.
 *
 * @param png_ptr The read structure, its header read by readPngLayout()
 * @param row_pointers One pointer per row, each to rowbytes bytes
 * @return Whether the rows could be read
 */
bool readPngRows(png_structp png_ptr, png_bytep *row_pointers) {
    // NOLINTNEXTLINE(modernize-avoid-setjmp-longjmp): libpng reports its errors by longjmp
    if(setjmp(png_jmpbuf(png_ptr))) {
        return false;
    }
    png_read_image(png_ptr, row_pointers);
    return true;
}

/******************************************************************************/
/** @brief The text of an error number of the system @param number The number @return Its text */
std::string systemError(int number) {
    return std::generic_category().message(number);
}

/******************************************************************************/
/** @brief Why libpng gave up on an image */
struct PngError {
    std::string text;     ///< What libpng says
    int system_error = 0; ///< errno at that moment
};

/**
 * Keeps the error libpng reports in the PngError given to the structure, and returns to the setjmp of
 * the function that called libpng, as libpng requires.
 *
 * @param png_ptr The structure @param message What is wrong
 */
[[noreturn]] void onPngError(png_structp png_ptr, png_const_charp message) {
    auto *const error = static_cast<PngError *>(png_get_error_ptr(png_ptr));
    error->system_error = errno;
    error->text = message;
    png_longjmp(png_ptr, 1);
}

/******************************************************************************/
/**
 * Writes an image with 8 bits per channel, RGB. libpng reports an error by a longjmp to the setjmp
 * here, so this function has no object with a destructor.
 *
 * @param png_ptr The write structure @param info_ptr The info structure
 * @param fp The file, open for writing
 * @param rgb The bytes of the image, row by row
 * @param width The width in pixels @param height The height in pixels
 * @return Whether libpng accepted and wrote the image
 */
bool writePng(
    png_structp png_ptr,
    png_infop info_ptr,
    std::FILE *fp,
    const unsigned char *rgb,
    int width,
    int height
) {
    // NOLINTNEXTLINE(modernize-avoid-setjmp-longjmp): libpng reports its errors by longjmp
    if(setjmp(png_jmpbuf(png_ptr))) {
        return false;
    }
    png_init_io(png_ptr, fp);
    png_set_IHDR(
        png_ptr,
        info_ptr,
        static_cast<png_uint_32>(width),
        static_cast<png_uint_32>(height),
        8,                  // bit depth
        PNG_COLOR_TYPE_RGB, // color type
        PNG_INTERLACE_NONE,
        PNG_COMPRESSION_TYPE_DEFAULT,
        PNG_FILTER_TYPE_DEFAULT
    );
    png_write_info(png_ptr, info_ptr);
    for(int y = 0; y < height; ++y) {
        png_write_row(
            png_ptr,
            rgb + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 3
        );
    }
    png_write_end(png_ptr, info_ptr);
    return true;
}

/******************************************************************************/
/**
 * Reports an image that could not be written.
 *
 * @param filename The file @param cause Why
 * @throws GException always
 */
[[noreturn]] void throwNotWritten(const std::string &filename, const std::string &cause) {
    throw Gem::Common::GException(
        Gem::Common::GErrorStreamer()
        << "The image " << filename << " could not be written: " << cause << '\n'
    );
}

} // namespace

/******************************************************************************/
/**
 * Loads a PNG file from disk and outputs an RGB array (unsigned char, 8 bits/channel),
 * storing it in a std::vector<unsigned char>. Also outputs the image dimensions.
 *
 * @param filename  The name of the PNG file to be loaded (as a std::string)
 * @param out_data   A reference to a std::vector<unsigned char> to hold the raw RGB data
 * @param out_width  A reference to an integer for the width of the image
 * @param out_height A reference to an integer for the height of the image
 * @return A boolean indicating whether the loading was successful
 */
bool loadPngToRGB(
    const std::string &filename,
    std::vector<unsigned char> &out_data,
    int &out_width,
    int &out_height
) {
    // Open the file using C stdio; it is closed on every way out
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> const fp(
        std::fopen(filename.c_str(), "rb"),
        &std::fclose
    );
    if(!fp) {
        std::cerr << "Error opening the PNG file: " << filename << '\n';
        return false;
    }

    // Create the main libpng structures
    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if(!png_ptr) {
        return false;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if(!info_ptr) {
        png_destroy_read_struct(&png_ptr, nullptr, nullptr);
        return false;
    }

    PngLayout layout;
    if(!readPngLayout(png_ptr, info_ptr, fp.get(), layout)) {
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        return false;
    }

    // The rows as libpng delivers them, and one pointer per row into them
    const auto height = static_cast<std::size_t>(layout.height);
    std::vector<png_byte> image_data(layout.rowbytes * height);
    std::vector<png_bytep> row_pointers(height);
    for(std::size_t y = 0; y < height; y++) {
        row_pointers[y] = image_data.data() + y * layout.rowbytes;
    }

    const bool rows_read = readPngRows(png_ptr, row_pointers.data());
    png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
    if(!rows_read) {
        return false;
    }

    // We want pure 3-channel RGB data (24 bits total); the alpha channel was removed above.
    // Copy (width * 3) bytes per row.
    const std::size_t out_row = static_cast<std::size_t>(layout.width) * 3;
    out_data.resize(out_row * height);
    for(std::size_t y = 0; y < height; y++) {
        std::memcpy(
            out_data.data() + y * out_row,
            image_data.data() + y * layout.rowbytes,
            out_row
        );
    }

    // Set the width/height references
    out_width = layout.width;
    out_height = layout.height;

    return true;
}

/******************************************************************************/
/**
     * @brief Writes a raw 8-bit RGB array (3 bytes per pixel) to a PNG file.
     *
     * This function writes the contents of an RGB buffer to a PNG file using libpng.
     * The provided vector must contain at least (width * height * 3) bytes, representing
     * the RGB channels in row-major order (row by row).
     *
     * @param filename  The path to the output PNG file.
     * @param rgb_data   A vector of unsigned char containing the RGB data.
     * @param width     The width of the image in pixels.
     * @param height    The height of the image in pixels.
     * @throws GException if the file could not be written, with its name and the cause
     */
void writeRGBtoPNG(
    const std::string &filename,
    const std::vector<unsigned char> &rgb_data,
    int width,
    int height
) {
    // Basic sanity check: ensure rgb_data has enough bytes
    if(rgb_data.size() < static_cast<size_t>(width) * height * 3) {
        throwNotWritten(filename, "the image data is too small for its width and height");
    }

    // Open the file in binary write mode; it is closed on every way out
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> const fp(
        std::fopen(filename.c_str(), "wb"),
        &std::fclose
    );
    if(!fp) {
        throwNotWritten(filename, systemError(errno));
    }

    // libpng reports what is wrong to onPngError(), which keeps it here
    PngError error;
    png_structp png_ptr =
        png_create_write_struct(PNG_LIBPNG_VER_STRING, &error, &onPngError, nullptr);
    png_infop info_ptr = png_ptr != nullptr ? png_create_info_struct(png_ptr) : nullptr;
    const bool written = info_ptr != nullptr &&
                         writePng(png_ptr, info_ptr, fp.get(), rgb_data.data(), width, height);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if(not written) {
        // The system has a cause of its own only where a write to the file failed
        throwNotWritten(
            filename,
            "libpng: " + (error.text.empty() ? "no memory for its structures" : error.text) +
                (std::ferror(fp.get()) != 0 ? " (" + systemError(error.system_error) + ")" : "")
        );
    }

    // The last bytes leave the buffer here, not in the close, which could not report a full disk
    if(std::fflush(fp.get()) != 0) {
        throwNotWritten(filename, systemError(errno));
    }
}

/**
 * Loads the image @p file_name (PNG, the only format supported) into an RGB array and extracts its
 * dimensions. Every call reads the file it names.
 *
 * @param file_name The name of the image on disc from where the image shall be loaded
 * @param image_data_vec The vector into which the RGB data shall be stored
 * @param width The width of the disc image
 * @param height The height of the disc image
 * @return A boolean indicating whether loading of the image was successful
 */
bool loadImageToRGB(
    const std::string &file_name,
    std::vector<unsigned char> &image_data_vec,
    int &width,
    int &height
) {
    auto const suffix = std::filesystem::path(file_name).extension();
    if(suffix != ".PNG" && suffix != ".png") {
        std::cout << "loadImageToRGB: " << file_name << " is not a PNG file" << '\n';
        return false;
    }
    if(not loadPngToRGB(file_name, image_data_vec, width, height)) {
        std::cout << "Loading PNG image " << file_name << " from disc into RGB failed" << '\n';
        return false;
    }
    std::cout << "Successfully loaded PNG image " << file_name << " from disc into RGB" << '\n';
    return true;
}

/**
     * Transfers an image to a local data structure in float format. This
     * function also extracts the image dimensions (see loadImageToRGB()).
     *
     * @param file_name The name of the image on disc from where the image shall be loaded
     * @param image_data_f_vec The vector into which the RGB data shall be stored in float format
     * @param width The width of the disc image
     * @param height The height of the disc image
     * @return A boolean indicating whether loading of the image was successful
     */
bool loadImageToFloat(
    const std::string &file_name,
    std::vector<float> &image_data_f_vec,
    int &width,
    int &height
) {
    // Load the image in RGB format
    std::vector<unsigned char> image_data_vec;
    if(not loadImageToRGB(file_name, image_data_vec, width, height)) {
        return false;
    }

    const std::size_t channel_size = image_data_vec.size();
    if(channel_size != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Invalid dimensions " << width << " / " << height << '\n'
        );
    }

    // Transfer the channels to floats in the range 0..1
    image_data_f_vec =
        image_data_vec |
        std::views::transform([](auto c) { return static_cast<float>(c) / 255.0f; }) |
        std::ranges::to<std::vector<float>>();

    return true;
}

/**
     * Writes an image in RGB format to disc. Note that this function will
     * become more useful when further graphics formats are supported.
     *
     * @param file_name The name of the file to which data should be written
     * @param image_data_vec The RGB-data to be copied to disc
     * @param width The width of the target image
     * @param height The height of the target image
     * @return Whether the format is supported
     * @throws GException if the file could not be written
     */
bool saveRGBImageToFile(
    const std::string &file_name,
    const std::vector<unsigned char> &image_data_vec,
    const int width,
    const int height
) {
    // The extension of the file name decides the format (only PNG is supported)
    auto const suffix = std::filesystem::path(file_name).extension();
    if(suffix == ".PNG" || suffix == ".png") {
        writeRGBtoPNG(file_name, image_data_vec, width, height);
        return true;
    }

    return false;
}

/**
     * Writes an image in float format to disc. Note that this function will
     * become more useful when further graphics formats are supported.
     *
     * @param file_name The name of the file to which data should be written
     * @param image_data_f_vec The float-data to be copied to disc
     * @param width The width of the target image
     * @param height The height of the target image
     * @return Whether the format is supported
     * @throws GException if the file could not be written
     */
bool saveFloatImageToFile(
    const std::string &file_name,
    const std::vector<float> &image_data_f_vec,
    const int width,
    const int height
) {
    // Check the dimensions
    if(image_data_f_vec.size() !=
       static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3U) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Invalid dimensions: " << "width = " << width << " / "
            << "height = " << height << " / width * height * 3 = " << width * height * 3
            << " / imageData_f_vec.size() = " << image_data_f_vec.size() << '\n'
        );
    }

    // Convert the float-vector to RGB (clamp each value to [0, 1] to avoid out-of-range issues)
    const auto image_data_vec = image_data_f_vec | std::views::transform([](float channel_value) {
                                    return static_cast<unsigned char>(
                                        std::round(std::clamp(channel_value, 0.0f, 1.0f) * 255.0f)
                                    );
                                }) |
                                std::ranges::to<std::vector<unsigned char>>();

    return saveRGBImageToFile(file_name, image_data_vec, width, height);
}
} /* namespace Gem::Geneva::MonaLisa */
