// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/timeline_render.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

using dc::f32;
using dc::f64;
using dc::s64;
using dc::u16;
using dc::u64;
using dc::usize;

namespace {

using dc::ErrorCode;
using dc::formats::PcmAudio;
using namespace dc::mastering;  // NOLINT(google-build-using-namespace): the test uses many names.

/// Gives the left sample of a frame of interleaved stereo.
f32 L(const std::vector<f32>& v, s64 frame) {
    return v.at(static_cast<usize>(frame) * 2);
}

/// Gives the right sample of a frame of interleaved stereo.
f32 R(const std::vector<f32>& v, s64 frame) {
    return v.at(static_cast<usize>(frame) * 2 + 1);
}

/// Makes audio of a constant value in all channels.
std::shared_ptr<const PcmAudio> constant(s64 frames, f32 value, u16 channels = 2) {
    auto a = std::make_shared<PcmAudio>();
    a->sample_rate = 44100;
    a->channels = channels;
    a->samples.assign(static_cast<usize>(frames) * channels, value);
    return a;
}

/// Makes audio where each frame holds its own index / 1e6, so that a test can see which frame plays.
std::shared_ptr<const PcmAudio> ramp(s64 frames) {
    auto a = std::make_shared<PcmAudio>();
    a->sample_rate = 44100;
    a->channels = 2;
    a->samples.resize(static_cast<usize>(frames) * 2);
    for (usize i = 0; i < static_cast<usize>(frames); ++i) {
        a->samples[i * 2] = static_cast<f32>(i) * 1e-6F;
        a->samples[i * 2 + 1] = -static_cast<f32>(i) * 1e-6F;
    }
    return a;
}

/// A timeline with its media audio.
struct Fixture {
    Timeline timeline;  ///< The timeline.
    MediaAudio audio;   ///< The audio of its media.

    /// Adds a media file with audio and gives its identifier.
    u64 add(std::shared_ptr<const PcmAudio> a) {
        Media m;
        m.name = "m";
        m.samples = static_cast<s64>(a->frames());
        m.channels = a->channels;
        const u64 id = timeline.add_media(m).value();
        audio[id] = std::move(a);
        return id;
    }

    /// Adds an event and gives its identifier.
    u64 event(u64 media, s64 start, s64 length, dc::s32 layer = 0) {
        Event e;
        e.media = media;
        e.start = start;
        e.length = length;
        e.layer = layer;
        return timeline.insert_event(e, false).value();
    }

    /// Makes the plan.
    std::shared_ptr<const RenderPlan> plan() const { return RenderPlan::make(timeline.state(), audio).value(); }

    /// Renders the whole timeline.
    std::vector<f32> render(s64 from = 0, s64 to = -1) const {
        const auto p = plan();
        auto out = render_range(p, from, to < 0 ? p->end() : to);
        EXPECT_TRUE(out.ok());
        return out.value().samples;
    }
};

/// Checks that an event plays its media at its place, with silence outside and past the media end.
TEST(TimelineRender, PlaysEventsInPlace) {
    Fixture f;
    const u64 m = f.add(constant(588 * 50, 0.5F));
    f.event(m, 10, 100);
    const auto out = f.render(0, sector_to_samples(120));
    EXPECT_FLOAT_EQ(out[0], 0.0F);
    EXPECT_FLOAT_EQ(L(out, sector_to_samples(10)), 0.5F);
    EXPECT_FLOAT_EQ(R(out, sector_to_samples(60) - 1), 0.5F);
    EXPECT_FLOAT_EQ(L(out, sector_to_samples(60)), 0.0F);  // the media ends after 50 sectors
    EXPECT_FLOAT_EQ(L(out, sector_to_samples(115)), 0.0F);
}

/// Checks the media offset, a mono source and the mute.
TEST(TimelineRender, OffsetMonoAndMute) {
    Fixture f;
    const u64 r = f.add(ramp(44100));
    Event e;
    e.media = r;
    e.start = 0;
    e.length = 10;
    e.offset = 1000;
    const u64 id = f.timeline.insert_event(e, false).value();
    auto out = f.render();
    EXPECT_NEAR(out[0], 1000e-6F, 1e-9F);
    EXPECT_NEAR(R(out, 5), -1005e-6F, 1e-9F);
    ASSERT_TRUE(f.timeline.set_gain(id, 0.0, true).ok());
    out = f.render();
    EXPECT_FLOAT_EQ(out[10], 0.0F);

    Fixture g;
    const u64 mono = g.add(constant(44100, 0.25F, 1));
    g.event(mono, 0, 10);
    const auto o2 = g.render();
    EXPECT_FLOAT_EQ(o2[100], 0.25F);
    EXPECT_FLOAT_EQ(o2[101], 0.25F);
}

/// Checks the fade shapes, the gain and the volume and pan envelopes.
TEST(TimelineRender, FadesGainAndEnvelopes) {
    Fixture f;
    const u64 m = f.add(constant(44100 * 10, 1.0F));
    const u64 id = f.event(m, 0, 300);
    ASSERT_TRUE(f.timeline.set_fades(id, Fade{FadeShape::linear, 100}, Fade{FadeShape::slow, 100}).ok());
    auto out = f.render();
    EXPECT_FLOAT_EQ(out[0], 0.0F);
    EXPECT_NEAR(L(out, sector_to_samples(50)), 0.5F, 1e-4F);
    EXPECT_FLOAT_EQ(L(out, sector_to_samples(150)), 1.0F);
    EXPECT_NEAR(L(out, sector_to_samples(250)), 0.125F, 1e-3F);  // slow fade-out: (0.5)^3

    ASSERT_TRUE(f.timeline.set_fades(id, Fade{}, Fade{}).ok());
    ASSERT_TRUE(f.timeline.set_gain(id, -6.0, false).ok());
    ASSERT_TRUE(f.timeline.set_volume_envelope(id, {{0, 0.0}, {200, -20.0}}).ok());
    ASSERT_TRUE(f.timeline.set_pan_envelope(id, {{0, -1.0}, {300, 1.0}}).ok());
    out = f.render();
    const f32 g6 = std::pow(10.0F, -6.0F / 20.0F);
    EXPECT_NEAR(out[0], g6, 1e-5F);          // pan -1: left at full level
    EXPECT_NEAR(out[1], 0.0F, 1e-6F);        // right silent
    const s64 mid = sector_to_samples(100);  // volume -10 dB, pan -1/3
    EXPECT_NEAR(L(out, mid), g6 * std::pow(10.0F, -0.5F), 1e-4F);
    EXPECT_NEAR(R(out, mid), g6 * std::pow(10.0F, -0.5F) * (2.0F / 3.0F), 1e-3F);
    const s64 late = sector_to_samples(250);  // after the last point: -20 dB
    EXPECT_NEAR(R(out, late), g6 * 0.1F, 1e-4F);
}

/// Checks the crossfade of two events on different layers.
TEST(TimelineRender, CrossfadeBetweenLayers) {
    Fixture f;
    const u64 m = f.add(constant(44100 * 10, 1.0F));
    f.event(m, 0, 300, 0);
    f.event(m, 200, 300, 1);
    const auto plan = f.plan();
    EXPECT_EQ(plan->events()[0].fade_out, sector_to_samples(100));
    EXPECT_EQ(plan->events()[1].fade_in, sector_to_samples(100));
    const auto out = f.render();
    for (s64 s : {s64{100}, s64{220}, s64{250}, s64{290}, s64{400}}) {
        EXPECT_NEAR(L(out, sector_to_samples(s)), 1.0F, 1e-3F) << s;  // linear in and out sum to 1
    }
    // An event inside another event on the other layer is mixed on top, without a crossfade.
    Fixture g;
    const u64 n = g.add(constant(44100 * 10, 0.25F));
    g.event(n, 0, 300, 0);
    g.event(n, 100, 50, 1);
    const auto o2 = g.render();
    EXPECT_FLOAT_EQ(L(o2, sector_to_samples(120)), 0.5F);
}

/// Checks the effects: "eq3" at 0 dB passes, a low cut lowers bass, an unknown effect fails.
TEST(TimelineRender, Effects) {
    Fixture f;
    const u64 m = f.add(constant(44100 * 2, 0.5F));
    const u64 id = f.event(m, 0, 150);
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"eq3", {}, false}}).ok());
    auto out = f.render();
    EXPECT_NEAR(L(out, sector_to_samples(100)), 0.5F, 1e-3F);
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"eq3", {{"low", -24.0F}}, false}}).ok());
    out = f.render();
    EXPECT_LT(std::fabs(L(out, sector_to_samples(100))), 0.05F);  // DC is in the low band
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"eq3", {{"low", -24.0F}}, true}}).ok());
    out = f.render();
    EXPECT_NEAR(L(out, sector_to_samples(100)), 0.5F, 1e-6F);  // bypassed
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"echo", {{"wet", 1.0F}}, false}}).ok());
    EXPECT_TRUE(RenderPlan::make(f.timeline.state(), f.audio).ok());
    out = f.render();
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"wah", {}, false}}).ok());
    EXPECT_EQ(RenderPlan::make(f.timeline.state(), f.audio).error().code, ErrorCode::invalid_argument);
    ASSERT_TRUE(f.timeline.set_effects(id, {EventEffect{"echo", {{"nope", 1.0F}}, false}}).ok());
    EXPECT_FALSE(RenderPlan::make(f.timeline.state(), f.audio).ok());
}

/// Checks that the plan needs the audio of each media file at 44.1 kHz.
TEST(TimelineRender, PlanChecksAudio) {
    Fixture f;
    const u64 m = f.add(constant(44100, 0.5F));
    f.event(m, 0, 10);
    MediaAudio none;
    EXPECT_EQ(RenderPlan::make(f.timeline.state(), none).error().code, ErrorCode::not_found);
    auto wrong = std::make_shared<PcmAudio>(*f.audio[m]);
    wrong->sample_rate = 48000;
    MediaAudio bad{{m, wrong}};
    EXPECT_EQ(RenderPlan::make(f.timeline.state(), bad).error().code, ErrorCode::invalid_argument);
}

/// Checks that block-by-block render after a seek gives the same audio as one render.
TEST(TimelineRender, BlocksMatchOneRender) {
    Fixture f;
    const u64 r = f.add(ramp(44100 * 3));
    const u64 id = f.event(r, 5, 150);
    ASSERT_TRUE(f.timeline.set_fades(id, Fade{FadeShape::smooth, 30}, Fade{FadeShape::sharp, 30}).ok());
    f.event(r, 100, 100, 1);
    const auto whole = f.render();
    auto renderer = Renderer::make(f.plan()).value();
    renderer->seek(0);
    std::vector<f32> parts(whole.size());
    for (usize done = 0; done < parts.size(); done += 778) {
        const usize n = std::min<usize>(778, parts.size() - done);
        renderer->render(std::span<f32>(parts).subspan(done, n));
    }
    EXPECT_EQ(parts, whole);
}

/// Checks the shuttle: normal play, double speed, reverse, stop, and no allocation.
TEST(TimelineRender, PlayerShuttle) {
    Fixture f;
    const u64 r = f.add(ramp(44100 * 2));
    f.event(r, 0, 150);
    auto player = TimelinePlayer::make(f.plan()).value();
    std::vector<f32> out(2000);
    player->seek(100.0);
    {
        dc::testing::AllocGuard guard;
        player->process(out);
        EXPECT_EQ(guard.count(), 0U);
    }
    EXPECT_NEAR(out[0], 100e-6F, 1e-9F);
    EXPECT_NEAR(out[2 * 999], 1099e-6F, 1e-9F);
    player->set_rate(2.0);
    player->process(out);
    EXPECT_NEAR(out[2 * 10], (1100 + 20) * 1e-6F, 1e-9F);
    player->set_rate(-1.5);
    player->seek(10000.5);
    {
        dc::testing::AllocGuard guard;
        player->process(out);
        EXPECT_EQ(guard.count(), 0U);
    }
    EXPECT_NEAR(out[0], 10000.5e-6F, 1e-8F);
    EXPECT_NEAR(out[2 * 4], 9994.5e-6F, 1e-8F);
    EXPECT_NEAR(player->position(), 10000.5 - 1.5 * 1000, 1e-9);
    player->set_rate(9.0);
    EXPECT_DOUBLE_EQ(player->rate(), TimelinePlayer::max_rate);
    player->set_rate(0.0);
    player->process(out);
    EXPECT_FLOAT_EQ(out[10], 0.0F);
}

/// Checks the clip check: runs of three full-scale samples count, a single sample does not.
TEST(TimelineRender, ClipCheck) {
    Fixture f;
    auto a = std::make_shared<PcmAudio>();
    a->sample_rate = 44100;
    a->channels = 2;
    a->samples.assign(44100 * 2, 0.1F);
    a->samples[1000 * 2] = 1.0F;             // one sample: no clip
    for (usize i = 20000; i < 20005; ++i) {  // five in a row on the right: one clip
        a->samples[i * 2 + 1] = -1.0F;
    }
    for (usize i = 30000; i < 30003; ++i) {  // three in a row on the left: one clip
        a->samples[i * 2] = 1.2F;
    }
    const u64 m = f.add(a);
    f.event(m, 0, 75);
    const auto check = check_clips(f.plan());
    ASSERT_TRUE(check.ok());
    EXPECT_EQ(check.value().clips, 2);
    EXPECT_EQ(check.value().positions, (std::vector<s64>{20000, 30000}));
    EXPECT_FLOAT_EQ(check.value().peak, 1.2F);
    const auto cancelled = check_clips(f.plan(), {}, [](f64) { return false; });
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
}

}  // namespace
