// The texture is only redrawn inside a frame's dirty rect, so a frame that is
// replaced before the submission thread takes it must not lose its damage.

#include "render/FrameMailbox.h"

#include <include/core/SkPictureRecorder.h>

#include <gtest/gtest.h>

namespace {

xgu::render::DisplayList makeFrame(SkIRect dirty, SkISize size = SkISize::Make(200, 100)) {
    SkPictureRecorder recorder;
    recorder.beginRecording(SkRect::Make(size));
    xgu::render::DisplayList frame;
    frame.picture = recorder.finishRecordingAsPicture();
    frame.sizePx = size;
    frame.dirtyPx = dirty;
    return frame;
}

TEST(FrameMailboxTest, AReplacedFrameKeepsItsDamage) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 50, 50)));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(100, 60, 10, 10)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dirtyPx, SkIRect::MakeLTRB(0, 0, 110, 70));
}

TEST(FrameMailboxTest, AReplacedFullFrameStaysFull) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeEmpty()));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(10, 10, 5, 5)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_TRUE(frame->dirtyPx.isEmpty());
}

TEST(FrameMailboxTest, AResizeBetweenFramesRedrawsEverything) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 5, 5), SkISize::Make(100, 100)));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(10, 10, 5, 5), SkISize::Make(200, 100)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_TRUE(frame->dirtyPx.isEmpty());
}

TEST(FrameMailboxTest, ATakenFrameIsNotMergedIntoTheNext) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 50, 50)));
    ASSERT_TRUE(mailbox.take());
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(100, 60, 10, 10)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dirtyPx, SkIRect::MakeXYWH(100, 60, 10, 10));
}

} // namespace
