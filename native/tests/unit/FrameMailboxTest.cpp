// The texture is only redrawn inside a frame's damage, so a frame that is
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
    frame.damage = dirty;
    return frame;
}

TEST(FrameMailboxTest, AReplacedFrameKeepsItsDamage) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 50, 50)));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(100, 60, 10, 10)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->damage.bounds(), SkIRect::MakeLTRB(0, 0, 110, 70));
}

TEST(FrameMailboxTest, DamageThatIsFarApartStaysApart) {
    xgu::render::FrameMailbox mailbox;
    const SkISize size = SkISize::Make(1000, 1000);
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 50, 50), size));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(900, 900, 10, 10), size));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->damage.area(), 50 * 50 + 10 * 10);
}

TEST(FrameMailboxTest, AReplacedFullFrameStaysFull) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeEmpty()));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(10, 10, 5, 5)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_TRUE(frame->damage.isEmpty());
}

TEST(FrameMailboxTest, AResizeBetweenFramesRedrawsEverything) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 5, 5), SkISize::Make(100, 100)));
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(10, 10, 5, 5), SkISize::Make(200, 100)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_TRUE(frame->damage.isEmpty());
}

TEST(FrameMailboxTest, ATakenFrameIsNotMergedIntoTheNext) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 50, 50)));
    ASSERT_TRUE(mailbox.take());
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(100, 60, 10, 10)));
    std::optional<xgu::render::DisplayList> frame = mailbox.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->damage.bounds(), SkIRect::MakeXYWH(100, 60, 10, 10));
}

TEST(FrameMailboxTest, ABackdropIsPaintedAsAWhole) {
    xgu::render::FrameMailbox mailbox;
    mailbox.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 10, 10)));
    xgu::render::DisplayList frame = makeFrame(SkIRect::MakeXYWH(40, 0, 10, 10));
    // Between the two, where neither of them was; the second one only touches the first.
    frame.backdrops = {SkIRect::MakeXYWH(30, 25, 10, 20), SkIRect::MakeXYWH(20, 5, 10, 25),
                       SkIRect::MakeXYWH(100, 0, 10, 10)};
    mailbox.publish(frame);
    EXPECT_EQ(mailbox.take()->damage.bounds(), SkIRect::MakeLTRB(0, 0, 50, 45));
}

// A frame with a texture of the host is painted again when the texture changes.
class FrameMailboxRefreshTest : public ::testing::Test {
protected:
    xgu::render::DisplayList frameWithTexture(SkIRect dirty) const {
        xgu::render::DisplayList frame = makeFrame(dirty);
        frame.hostImages.push_back({shown_, SkIRect::MakeXYWH(20, 30, 40, 50)});
        return frame;
    }

    const std::shared_ptr<xgu::HostTexture> shown_ = std::make_shared<xgu::HostTexture>(1, 4u, 4u, nullptr);
    const xgu::HostTexture other_{2, 4, 4, nullptr};
    xgu::render::FrameMailbox mailbox_;
};

TEST_F(FrameMailboxRefreshTest, APaintedFrameComesBackForTheTextureAlone) {
    mailbox_.publish(frameWithTexture(SkIRect::MakeEmpty()));
    const SkPicture* picture = mailbox_.take()->picture.get();
    EXPECT_TRUE(mailbox_.shows(*shown_));
    EXPECT_FALSE(mailbox_.shows(other_));
    EXPECT_FALSE(mailbox_.refresh(other_));
    EXPECT_FALSE(mailbox_.hasPending());
    ASSERT_TRUE(mailbox_.refresh(*shown_));
    ASSERT_TRUE(mailbox_.hasPending());
    std::optional<xgu::render::DisplayList> frame = mailbox_.take();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->picture.get(), picture);
    EXPECT_EQ(frame->damage.bounds(), SkIRect::MakeXYWH(20, 30, 40, 50));
    EXPECT_TRUE(mailbox_.refresh(*shown_)) << "and as often as it changes";
}

TEST_F(FrameMailboxRefreshTest, AWaitingFrameGrowsByTheTexture) {
    mailbox_.publish(frameWithTexture(SkIRect::MakeXYWH(0, 0, 10, 10)));
    ASSERT_TRUE(mailbox_.refresh(*shown_));
    EXPECT_EQ(mailbox_.take()->damage.bounds(), SkIRect::MakeLTRB(0, 0, 60, 80));
    mailbox_.publish(frameWithTexture(SkIRect::MakeEmpty()));
    ASSERT_TRUE(mailbox_.refresh(*shown_));
    EXPECT_TRUE(mailbox_.take()->damage.isEmpty()) << "the whole frame stays the whole frame";
}

TEST_F(FrameMailboxRefreshTest, AFrameWithoutTheTextureEndsIt) {
    mailbox_.publish(frameWithTexture(SkIRect::MakeEmpty()));
    mailbox_.publish(makeFrame(SkIRect::MakeXYWH(0, 0, 5, 5)));
    ASSERT_TRUE(mailbox_.take());
    EXPECT_FALSE(mailbox_.shows(*shown_));
    EXPECT_FALSE(mailbox_.refresh(*shown_));
    EXPECT_FALSE(mailbox_.hasPending());
}

} // namespace
