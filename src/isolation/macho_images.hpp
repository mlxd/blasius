// SPDX-License-Identifier: Apache-2.0
/**
 * @file macho_images.hpp
 * @brief The images dyld has loaded, in a form that is safe to read while other threads load and
 *        unload libraries (macOS; empty elsewhere).
 *
 * dyld's own list is addressed by index, and an index can name another image, or an unmapped one,
 * from one call to the next. This list is kept by dyld's add and remove callbacks instead. The remove
 * callback runs before the image is unmapped and waits for a reader, so inside with_loaded_images()
 * every header stays readable.
 */
#ifndef BLASIUS_ISOLATION_MACHO_IMAGES_HPP
#define BLASIUS_ISOLATION_MACHO_IMAGES_HPP

#ifdef __APPLE__
#include <cstdint>
#include <functional>
#include <mach-o/loader.h>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace blasius::isolation {

/** @brief One loaded image. */
struct LoadedImage {
    const mach_header_64* header{nullptr};
    std::intptr_t slide{0};
    std::string path;

    /** @brief Whether it is one of the system's own libraries, which are never unmapped. */
    [[nodiscard]] bool system() const { return path.starts_with("/usr/lib/") || path.starts_with("/System/"); }
};

/** @brief How many images have been loaded and unloaded: equal counts mean an unchanged list. */
struct ImageCounts {
    std::uint64_t added{0};
    std::uint64_t removed{0};
    std::uint64_t unlisted{0}; /**< Loaded when memory was out, so missing from the list. */
};

/** @brief The counts now. */
ImageCounts image_counts();

/** @brief A copy of the list. A header in it may be unmapped by the time it is read; the paths are safe. */
std::vector<LoadedImage> loaded_images();

/**
 * @brief Call @p read with the list while no image can be unmapped.
 * @param read Must not call dyld (`dlopen`, `dlsym`, `dladdr`, `_dyld_*`): a thread inside dyld may be
 *             waiting for @p read to return.
 */
void with_loaded_images(const std::function<void(std::span<const LoadedImage>)>& read);

/**
 * @brief The image a `dlopen` handle stands for.
 * @param handle An open handle; while it is held the header stays readable.
 * @return The image, or nullopt.
 */
std::optional<LoadedImage> image_of_handle(void* handle);

} // namespace blasius::isolation
#endif

#endif // BLASIUS_ISOLATION_MACHO_IMAGES_HPP
