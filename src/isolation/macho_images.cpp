// SPDX-License-Identifier: Apache-2.0
/**
 * @file macho_images.cpp
 * @brief dyld's image list, kept by its add and remove callbacks (macho_images.hpp).
 */
#include "macho_images.hpp"

#ifdef __APPLE__
#include <algorithm>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mutex>
#include <new>

namespace blasius::isolation {
namespace {

struct Registry {
    std::mutex mtx; /**< taken inside dyld's lock by the callbacks, so its holder never calls dyld */
    std::vector<LoadedImage> images;
    ImageCounts counts;
};

/** @brief The process's list; never destroyed, because dyld keeps calling. */
Registry& registry() {
    static auto* r = new Registry();
    return *r;
}

/** @brief dyld's image-added callback; also called once for every image loaded before. */
void onAdd(const mach_header* header, std::intptr_t slide) noexcept {
    if (header->magic != MH_MAGIC_64) { return; }
    Dl_info info{};
    const bool named = dladdr(header, &info) != 0 && info.dli_fname != nullptr;
    auto& r = registry();
    const std::lock_guard lock(r.mtx);
    ++r.counts.added;
    try {
        r.images.push_back(
            {.header = reinterpret_cast<const mach_header_64*>(header), .slide = slide, .path = named ? info.dli_fname : ""});
    } catch (const std::bad_alloc&) { // NOLINT(bugprone-empty-catch): an image the scans then don't see
    }
}

/** @brief dyld's image-removed callback, before the image is unmapped. */
void onRemove(const mach_header* header, std::intptr_t /*slide*/) noexcept {
    auto& r = registry();
    const std::lock_guard lock(r.mtx);
    ++r.counts.removed;
    std::erase_if(r.images, [&](const LoadedImage& im) { return static_cast<const void*>(im.header) == header; });
}

/** @brief The list, with the callbacks registered. */
Registry& watched() {
    static const bool registered = [] {
        // dyld can't unregister a callback: keep this image mapped for good.
        Dl_info self{};
        if (dladdr(reinterpret_cast<const void*>(&onAdd), &self) != 0 && self.dli_fname != nullptr) {
            (void)dlopen(self.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
        }
        // Remove first: an image that goes between the two is then never listed, not listed for ever.
        _dyld_register_func_for_remove_image(&onRemove);
        _dyld_register_func_for_add_image(&onAdd);
        return true;
    }();
    (void)registered;
    return registry();
}

} // namespace

ImageCounts image_counts() {
    auto& r = watched();
    const std::lock_guard lock(r.mtx);
    return r.counts;
}

std::vector<LoadedImage> loaded_images() {
    auto& r = watched();
    const std::lock_guard lock(r.mtx);
    return r.images;
}

void with_loaded_images(const std::function<void(std::span<const LoadedImage>)>& read) {
    auto& r = watched();
    const std::lock_guard lock(r.mtx);
    read(r.images);
}

std::optional<LoadedImage> image_of_handle(void* handle) {
    auto images = loaded_images();
    // The system's last: they are most of the list, and rarely the one asked for.
    std::ranges::stable_partition(images, [](const LoadedImage& im) { return !im.system(); });
    for (auto& im : images) {
        void* probe = dlopen(im.path.c_str(), RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD);
        if (probe == nullptr) { continue; }
        dlclose(probe);
        if (probe == handle) { return std::move(im); }
    }
    return std::nullopt;
}

} // namespace blasius::isolation
#endif
