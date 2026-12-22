#include "paint/KeptPicture.h"

#include <atomic>
#include <utility>

namespace xgu::paint {
namespace {

std::atomic<size_t> gTotalBytes{0};
std::atomic<size_t> gBudget{KeptPicture::kDefaultBudgetBytes};

} // namespace

KeptPicture::KeptPicture(sk_sp<SkPicture> recorded, size_t size) : picture(std::move(recorded)), bytes(size) {
    gTotalBytes.fetch_add(bytes, std::memory_order_relaxed);
}

KeptPicture::~KeptPicture() { gTotalBytes.fetch_sub(bytes, std::memory_order_relaxed); }

size_t KeptPicture::totalBytes() { return gTotalBytes.load(std::memory_order_relaxed); }

size_t KeptPicture::budget() { return gBudget.load(std::memory_order_relaxed); }

void KeptPicture::setBudget(size_t bytes) { gBudget.store(bytes, std::memory_order_relaxed); }

} // namespace xgu::paint
