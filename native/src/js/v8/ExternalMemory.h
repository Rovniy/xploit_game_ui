#pragma once

#include "core/MemoryAccount.h"

#include <include/core/SkImage.h>
#include <v8.h>

#include <cstdint>
#include <unordered_map>

namespace xgu::js {

// Tells V8 of the bitmaps that scripts keep alive. The elements may outlive the
// isolate, so what they hold of it is this, and close() lets go of the isolate.
class ExternalMemory final : public MemoryAccount {
public:
    explicit ExternalMemory(v8::Isolate* isolate) : isolate_(isolate) {}

    void close() { isolate_ = nullptr; }

    void adjust(int64_t bytes) override {
        if (isolate_) {
            isolate_->AdjustAmountOfExternalAllocatedMemory(bytes);
        }
    }

    // Counts `picture` for as long as somebody has what this returns, and once
    // for all of them: a page may make a pattern of the same picture in every frame.
    RefPtr<RefCounted> hold(const SkImage& picture) {
        if (const auto held = pictures_.find(picture.uniqueID()); held != pictures_.end()) {
            return RefPtr<RefCounted>(held->second);
        }
        const RefPtr<Picture> added = makeRef<Picture>(*this, picture.uniqueID());
        pictures_.emplace(added->id, added.get());
        added->charge.set(static_cast<int64_t>(picture.imageInfo().computeMinByteSize()));
        return added;
    }

private:
    struct Picture final : RefCounted {
        Picture(ExternalMemory& memory, uint32_t id) : memory(&memory), id(id), charge(this->memory) {}
        ~Picture() override { memory->pictures_.erase(id); }

        const RefPtr<ExternalMemory> memory;
        const uint32_t id;
        MemoryCharge charge;
    };

    v8::Isolate* isolate_;
    std::unordered_map<uint32_t, Picture*> pictures_; // by the id of the image
};

} // namespace xgu::js
