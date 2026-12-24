#pragma once

#include "layout/LayoutBox.h"
#include "render/DisplayList.h"

#include <include/core/SkImage.h>
#include <include/core/SkImageFilter.h>
#include <include/core/SkMatrix.h>
#include <include/core/SkRRect.h>
#include <include/core/SkRect.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

class SkCanvas;
class SkPictureRecorder;

namespace xgu::css {
class ComputedStyle;
struct Color;
struct ImageLayer;
enum class BorderStyle : uint8_t;
}

namespace xgu::dom {
class Document;
class Element;
}

namespace xgu::layout {
class LayoutEngine;
} // namespace xgu::layout

namespace xgu::text {
class InlineContent;
}

namespace xgu::paint {

class PendingImage;
struct ImageSource;
struct KeptPicture;
struct KeptRun;
struct StackedBox;

// Turns the laid-out box tree into a display list.
//
// Paint order follows a simplified CSS 2.1 Appendix E: a stacking context draws
// its own decorations, then negative z-index contexts, in-flow descendants,
// inline content, positioned descendants with z-index auto/0, and finally
// positive z-index contexts. "Descendants" are those at any depth, down to the
// next context; see stackedBoxes(). What is left out is listed in
// docs/css-support.md.
class Painter {
public:
    Painter(dom::Document& document, layout::LayoutEngine& layout);
    ~Painter();

    // Records the whole viewport. `widthPx`/`heightPx` are device pixels and
    // `dpr` converts the CSS pixels the layout works in. The display list also
    // carries the region that changed since the previous frame, so the provider
    // only has to rasterise that much; `fullDamage` forces the whole surface,
    // which a resize or a new surface needs.
    render::DisplayList paint(int widthPx, int heightPx, float dpr, uint64_t frameId, bool fullDamage = false);

    // From now on paint() leaves out a picture that is not decoded yet, instead of
    // waiting for it, and notes it here. The frame is then not one to show.
    void doNotWaitForPictures() { waitsForPictures_ = false; }
    std::vector<std::shared_ptr<PendingImage>> takeMissingPictures() { return std::exchange(missingPictures_, {}); }

    // Paints into a canvas the caller owns (golden tests, the CLI).
    void paintInto(SkCanvas& canvas);

private:
    void paintStackingContext(SkCanvas& canvas, layout::LayoutBox& box);
    // Without the descendants that leave the tree order, unless the box is the
    // stacking context that has to paint them.
    void paintBoxAndDescendants(SkCanvas& canvas, layout::LayoutBox& box, bool repaint = false,
                                bool isContext = false);
    // The same with the outlines that end a stacking context.
    void paintInside(SkCanvas& canvas, layout::LayoutBox& box, bool isContext);
    // The same from a picture, when the box looks as it did, see KeptPicture.
    void paintKept(SkCanvas& canvas, layout::LayoutBox& box, bool isContext);
    // What a stacking context paints apart, a number of boxes at a time. `next` counts
    // the runs of the context.
    void paintRuns(SkCanvas& canvas, layout::LayoutBox& context, std::span<const StackedBox> boxes, size_t& next);
    void paintRun(SkCanvas& canvas, const layout::LayoutBox& context, std::span<const StackedBox> boxes,
                  KeptRun& run);
    // Whether the boxes in a picture would find that they have not moved.
    bool isWhereItWas(const KeptPicture& kept) const;
    bool isWorthKeeping(const layout::LayoutBox::Painted& painted) const;
    // True when there is nothing left to do for the boxes in it, which are where they
    // were if `stays`.
    bool drawKept(SkCanvas& canvas, const KeptPicture& kept, bool stays);
    // Goes through the boxes in a picture to see where they are now.
    template <typename Paint>
    void followKept(SkCanvas& canvas, KeptPicture& kept, const Paint& paint);
    // Draws what `paint` does by way of a picture.
    template <typename Paint>
    std::unique_ptr<KeptPicture> record(SkCanvas& canvas, const layout::LayoutBox::Painted& before, const Paint& paint);
    // One of those, which may be deep inside `context`: what is between them still
    // clips and scrolls it.
    void paintStacked(SkCanvas& canvas, const layout::LayoutBox& context, const StackedBox& stacked);
    void paintDecorations(SkCanvas& canvas, layout::LayoutBox& box);
    // The background of the root element (or of <body>) covers the whole view.
    void paintCanvasBackground(SkCanvas& canvas);
    void paintBackground(SkCanvas& canvas, const layout::LayoutBox& box, const layout::Rect& area,
                         const SkRRect& outer, const SkRRect& inner);
    // The gradient or the image of a background or a mask.
    void paintImageLayer(SkCanvas& canvas, const layout::LayoutBox& box, const css::ImageLayer& layer,
                         const layout::Rect& area, const SkRRect& clip);
    // backdrop-filter: filters what the page has painted under the box so far.
    void paintBackdrop(SkCanvas& canvas, const layout::LayoutBox& box);
    void paintBorders(SkCanvas& canvas, const css::ComputedStyle& style, const std::array<float, 4>& widths,
                      const SkRRect& outer, const SkRRect& inner);
    // The ring between two outlines, in the colours and styles of its sides.
    void paintRing(SkCanvas& canvas, const std::array<float, 4>& widths, const std::array<css::BorderStyle, 4>& styles,
                   const std::array<css::Color, 4>& colors, const SkRRect& outer, const SkRRect& inner);
    void paintOutline(SkCanvas& canvas, const layout::LayoutBox& box);
    // The outlines of the boxes of `context` from `first` on, which wait for the
    // end of their stacking context, and forgets them.
    void paintOutlines(SkCanvas& canvas, const layout::LayoutBox& context, size_t first);
    void paintOuterShadows(SkCanvas& canvas, const layout::LayoutBox& box);
    void paintInsetShadows(SkCanvas& canvas, const layout::LayoutBox& box);
    void paintReplaced(SkCanvas& canvas, const layout::LayoutBox& box);
    // The part of a <canvas> that looks different since the last frame because a script
    // drew there, in the coordinates of the box.
    SkRect takeDrawnByScript(const layout::LayoutBox& box) const;
    void paintChildren(SkCanvas& canvas, layout::LayoutBox& box, bool repaintText);
    void paintInlineContent(SkCanvas& canvas, layout::LayoutBox& box);
    // Backgrounds and borders of <span>s and the like, one piece per line.
    void paintInlineDecorations(SkCanvas& canvas, const layout::LayoutBox& box, int part);
    // A thin thumb for each axis that actually overflows.
    void paintScrollbars(SkCanvas& canvas, layout::LayoutBox& box);
    // Selection highlight (before the glyphs) and caret (after them) for a
    // focused <input> or <textarea>.
    void paintTextControl(SkCanvas& canvas, layout::LayoutBox& box, text::InlineContent& content,
                          const layout::Rect& frame, bool beforeText);

    // What the box itself draws, without its descendants; empty when that is
    // nothing, so a bare wrapper that changes size damages no pixels.
    SkRect paintedBounds(const layout::LayoutBox& box) const;
    // The same for everything inside as well, in the box's own coordinates.
    SkRect subtreeBounds(const layout::LayoutBox& box) const;
    // The device pixels that something drawn in `area` can change.
    SkIRect deviceBounds(const SkRect& area) const;
    // The same for an area that is in device pixels already.
    SkIRect visibleDeviceBounds(const SkRect& mapped) const;
    // Notes where a box that draws in `painted` landed this frame and adds it to the
    // damage when that differs from where it was, or when a repaint was asked for.
    // False when the box draws nothing on the surface.
    bool trackDamage(layout::LayoutBox& box, const SkRect& painted, bool repaint);
    // True when a box and all that is painted with it is outside the clip and has not
    // changed since it was painted, so there is nothing to do for it.
    bool isOffSurface(layout::LayoutBox& box, bool isContext);
    // What was left out in a box that clips does not count when the box alone hides it.
    void hideInside(const layout::LayoutBox& box);
    // Damages where a box that is off the surface now was in the last frame.
    void leaveSurface(layout::LayoutBox& box, bool isContext);
    // Into what a box that clips has in it: its padding box, scrolled.
    void enterContent(SkCanvas& canvas, const layout::LayoutBox& box);
    // The same for every box that clips from below `context` down to `box`.
    void enterContent(SkCanvas& canvas, const layout::LayoutBox& context, const layout::LayoutBox* box);
    // From the coordinates in which something is painted to device pixels, and the clip
    // around it there. Every box needs both, and a canvas takes longer to work them out
    // than to record a small box.
    struct Space {
        SkMatrix matrix;
        SkIRect clip = SkIRect::MakeEmpty();
        // Clips to `bounds` as well, which are in the coordinates of now.
        void narrow(const SkRect& bounds);
    };
    // Puts the space back to what it was, as SkAutoCanvasRestore does for the canvas.
    class SpaceScope {
    public:
        explicit SpaceScope(Painter& painter) : painter_(painter), before_(painter.space_) {}
        ~SpaceScope() { painter_.space_ = before_; }
        SpaceScope(const SpaceScope&) = delete;
        SpaceScope& operator=(const SpaceScope&) = delete;

    private:
        Painter& painter_;
        const Space before_;
    };

    // What a src or a url() shows.
    ImageSource find(const std::string& reference);
    // Notes a picture that is drawn in `area`: one from a file, to hold it, and where a
    // texture of the host is, so that new contents can be shown without recording the
    // page again.
    void noteImage(const ImageSource& source, const SkRect& area);
    void addHostImage(const render::HostImage& added);
    // Those that show in what `paint` paints, which the frame gets as well.
    template <typename Paint>
    std::vector<render::HostImage> hostImagesOf(const Paint& paint);
    // Once the frame is recorded: holds its pictures until the next one is, and warns
    // when they are more than the cache is meant for.
    void keepPictures();

    dom::Document& document_;
    layout::LayoutEngine& layout_;
    render::DamageRegion damage_; // what changed this frame
    Space space_; // of the box that is being painted
    // What has been painted so far of the box that is being painted, without the box
    // itself: around it, in the coordinates of the content of that box, and whether any
    // of it is on the surface.
    struct Inside {
        SkRect reach = SkRect::MakeEmpty();
        bool onSurface = false;
        uint32_t boxes = 0;  // drawn
        bool live = false;   // these two: see LayoutBox::Painted
        bool leftOut = false;

        void join(const Inside& other) {
            reach.join(other.reach);
            onSurface = onSurface || other.onSurface;
            boxes += other.boxes;
            live = live || other.live;
            leftOut = leftOut || other.leftOut;
        }
    };
    Inside inside_;
    // Off for a frame in which what the boxes know of the last one does not hold.
    bool leavesOut_ = false;
    const std::unique_ptr<SkPictureRecorder> recorder_; // for the pictures of boxes
    bool recording_ = false;                            // one of those
    size_t keptInside_ = 0;                             // the bytes of the pictures drawn into it
    // Going through boxes that were drawn from a picture, only to see where they are now.
    bool tracksOnly_ = false;
    const std::unique_ptr<SkCanvas> nowhere_;
    std::vector<render::HostImage> hostImages_; // of this frame
    size_t texturesNoted_ = 0;                  // how often a texture of the host was painted
    std::vector<SkIRect> backdrops_;            // of this frame, see DisplayList
    std::vector<sk_sp<SkImage>> pictures_;      // from files, of this frame
    std::vector<sk_sp<SkImage>> heldPictures_;  // of the last one, see ImageCache
    bool warnedAboutPictures_ = false;
    bool waitsForPictures_ = true;
    std::vector<std::shared_ptr<PendingImage>> missingPictures_;
    // The filters around what is being painted, the outermost first.
    struct ActiveFilter {
        sk_sp<SkImageFilter> filter;
        SkMatrix matrix; // that its lengths are measured in
        SkIRect clip;    // of its result
    };
    std::vector<ActiveFilter> filters_;
    // Boxes with an outline, painted so far in the stacking contexts being painted.
    std::vector<const layout::LayoutBox*> outlines_;
    bool damageEverything_ = true;
    // Inside a subtree that has to be redrawn as a whole.
    bool damageSubtree_ = false;
    // Inside a subtree that is fully transparent: tracked, but not drawn.
    bool invisible_ = false;
    const layout::LayoutBox* canvasBackground_ = nullptr;
    const dom::Element* canvasBackgroundOwner_ = nullptr; // of the last frame; only compared
    bool hadRoot_ = false;
};

} // namespace xgu::paint