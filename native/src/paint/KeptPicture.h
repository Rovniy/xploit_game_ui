#pragma once

#include "layout/LayoutBox.h"
#include "render/DisplayList.h"

#include <include/core/SkImage.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkPicture.h>
#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace xgu::paint {

// What was painted with a box, for the frames in which it is painted again as it is.
// It is in the coordinates the border box is in: a box that moves, scrolls or fades is
// drawn from the same picture.
//
// It holds pictures of boxes inside instead of a copy of them, so that a change deep
// in the page makes anew only what is on the way to it.
struct KeptPicture {
    KeptPicture(sk_sp<SkPicture> recorded, size_t size);
    ~KeptPicture();
    KeptPicture(const KeptPicture&) = delete;
    KeptPicture& operator=(const KeptPicture&) = delete;

    const sk_sp<SkPicture> picture;
    const size_t bytes; // without the pictures it holds
    // Boxes inside whose outlines wait for the end of the stacking context around.
    std::vector<const layout::LayoutBox*> outlines;
    // What shows in it, see Painter::noteImage(): images from files, and textures of the
    // host with their places in the last frame.
    std::vector<sk_sp<SkImage>> images;
    std::vector<render::HostImage> hostImages;
    // Where the box was in the last frame. The bounds that the boxes inside remember are
    // still those when the box is there again.
    SkMatrix matrix;
    SkIRect clip = SkIRect::MakeEmpty();

    // Of all that are kept, in every view, and what they may take. When there is no
    // room for another one a box is recorded in every frame. Any thread.
    static constexpr size_t kDefaultBudgetBytes = 64u * 1024u * 1024u;
    static size_t totalBytes();
    static size_t budget();
    static void setBudget(size_t bytes);
};

// Boxes that a stacking context paints one after the other, in a picture of their own.
// Each cell of a grid may leave the tree order, and is too small for one by itself.
struct KeptRun {
    std::vector<const layout::LayoutBox*> boxes; // only compared
    std::unique_ptr<KeptPicture> picture;        // null when they are painted one by one
    layout::LayoutBox::Painted painted;
};
// From the lowest to the highest, a fixed number of boxes in each.
struct KeptRuns {
    std::vector<KeptRun> runs;
};

} // namespace xgu::paint
