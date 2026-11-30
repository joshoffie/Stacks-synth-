#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>

#include "Parameters.h"
#include "Wavetable.h"

namespace stacks
{

// Life's supply of shapes. While an oscillator plays, its table travels: from
// its own wave through one invented timbre after another (Tables::buildVariant,
// the journey). A background thread makes the journey's next keyframes one
// after another, and the audio thread carries them on a ring: the voices read
// between the two the position sits between, and each new keyframe takes the
// place of one long behind them. A slow journey keeps four keyframes on the
// ring; a fast one (Life Speed) moves through several in one block of audio,
// so the maker runs ahead of it by two blocks' worth, as far as the ring and
// a memory allowance let it. Keyframes are a small step apart, so the
// blend between them is the journey itself, the position never runs into a
// keyframe that has not arrived (it waits), and nothing is swapped while it can
// be heard. Every time a table starts (Life switched on, another sound, another
// wave) it sets out from somewhere new, so no two journeys are the same.
//
// A place on a journey is two numbers (where it set out from, the keyframe it
// has reached) and how far past that keyframe, so it can be written down: a
// hold (Freeze) names them, the ring sits exactly there for whatever table the
// oscillator plays, and a hold saved with a patch comes back as the same wave.
class LifeShapes : private juce::Thread
{
public:
    static constexpr int kRing = LifeRing::kSlots;
    static constexpr float kSpread = 0.5f;                  // a note sits up to this far ahead of the ring position (SynthVoice)
    static constexpr uint32_t kFirstKey = 8;                // keyframes start here; the numbers below belong to a table's own three
    static constexpr uint32_t kNone = 0xffffffffu;

    // One keyframe of one table. Never changes while anything can read it.
    struct Shape
    {
        uint32_t idea = 0;         // the keyframe's number
        uint32_t home = 0;         // the keyframe its journey set out from
        const TableRef* table = nullptr;
        uint32_t serial = 0;
        int frames = 0;
        std::vector<float> data;   // [frame][level][kStride]
        std::vector<float> level;  // [frame][Tables::kLifeComp]: see Tables::lifeLevel
    };

    struct Hold { uint32_t key = kFirstKey; float t = 0.0f; uint32_t home = kNone; };   // sit `t` of the way from keyframe `key` to the next, on the journey that set out from `home` (none: from `key` itself)

    LifeShapes();
    ~LifeShapes() override;

    void start();              // runs the maker on its own thread (the plug-in); without it, call serve() by hand (the tests)
    bool serve();              // one pass of the maker: takes back what the audio thread let go of, makes what is asked for; true if it made a shape
    void seed (juce::int64);   // repeatable starting points, for the tests (before the first tick)
    void wake();               // message thread: something is about to be asked for (a hold was loaded), look often for a moment

    // ---- audio thread ----------------------------------------------------
    // Once a block per oscillator, then heartbeat() once. `table` is what the
    // oscillator plays (null: nothing to reshape, or Life is off, and the ring
    // lets go of everything it made). `advance` is how many keyframes Life
    // moves on this block, `seconds` the block's length; `hold` (or null) sits
    // the ring at one place. Fills `out` for the voices and returns the
    // position on the ring (0 .. kRing) they should read at. With nothing
    // `sounding`, a ring whose keyframes are here is in at once: there is
    // nobody to hear it arrive, and the first note should get all of it.
    // `moved` (if given) is how many keyframes the position went through this
    // block: the voices read from that far behind the returned position up to it.
    float tick (int osc, const TableRef* table, float advance, float seconds, const Hold* hold, LifeRing& out, bool sounding = true, float* moved = nullptr) noexcept;
    // The most keyframes a second a table is taken through: one every two milliseconds for a table of up to
    // eight frames (a third of a millisecond to make), fewer for a bigger one, which costs more to make.
    static double maxKeysPerSecond (int frames) noexcept   { return 500.0 * 8.0 / (double) juce::jmax (8, frames); }
    // How many of a table's keyframes may be on the ring at once: sixteen megabytes of them, six at least.
    static int slotsFor (int frames) noexcept
    {
        const double bytes = (double) juce::jmax (1, frames) * Tables::kLevels * Tables::kStride * sizeof (float);
        return juce::jlimit (6, kRing, (int) (16.0e6 / bytes));
    }
    void heartbeat (juce::uint32 nowMs) noexcept       { lastTick.store (nowMs, std::memory_order_release); }
    // Where an oscillator's journey is, in seconds of drift: the moment it has reached, and how long it has
    // travelled since it set out. False while it has no table or has not set out.
    bool journey (int osc, double& moment, double& travelled) const noexcept;

    // ---- any thread ------------------------------------------------------
    uint32_t ideaShown (int osc, int slot) const noexcept;   // the keyframe a slot of the ring holds now (kNone: nothing yet)
    uint32_t homeKey (int osc) const noexcept;               // where this oscillator's journey set out from (or will, when it has a table)
    float gainShown (int osc) const noexcept;                // how far in its ring is, 0..1

    // ---- message thread: what a wave display draws -------------------------
    struct Shown
    {
        float amt = 0.0f, t = 0.0f;
        uint32_t idea[2] { kNone, kNone };
        std::shared_ptr<const Shape> made[2];   // null: nothing made there yet, the table itself
        float read (const TableRef&, float level, float morph, float phase) const noexcept;
    };
    Shown shown (int osc, float pos, float amt) const;

    int shapesAlive() const;   // shapes in existence, spares included (tests: nothing leaks)

private:
    static constexpr int kReturns = 256;
    static constexpr float kRise = 0.25f, kFall = 0.03f;    // seconds for a ring to ease in, and out before it is moved somewhere else
    static constexpr float kQuiet = 0.05f;                  // seconds a ring has been out before its slots may be changed under it

    struct Osc
    {
        Osc();
        // the audio thread's
        const TableRef* table = nullptr;
        int frames = 0;                       // of that table, as it was when the ring took it
        uint32_t serial = 0;
        const Shape* held[kRing] {};          // slot i carries keyframe key[i] (always i more than a multiple of kRing), or nothing
        uint32_t key[kRing] {};
        double pos = 0.0;                     // keyframe number and how far past it
        uint32_t homeNow = kFirstKey;         // the journey the ring's keyframes belong to
        uint32_t dice = 1;                    // where the next journey sets out from is drawn from this
        bool placed = false;                  // pos means something for this table
        float gain = 0.0f, quiet = 1.0f;
        // shared
        std::atomic<const TableRef*> wanted { nullptr };   // the table to make shapes of
        std::atomic<juce::uint64> want { kNone };          // the next keyframe the ring is missing (low half; kNone: nothing) and the journey it is on (high half)
        std::atomic<uint32_t> home { kFirstKey };
        std::atomic<uint32_t> wantTo { 0 };                // the last keyframe the ring wants made ahead (written before `want`)
        juce::AbstractFifo arrivals { kRing + 1 };         // the maker's latest, until the audio thread takes them
        const Shape* arrived[kRing + 1] {};
        std::atomic<uint32_t> shownIdea[kRing];
        std::atomic<float> shownGain { 0.0f };
        juce::AbstractFifo returns { kReturns };
        const Shape* returned[kReturns] {};
        // the maker's, and the displays' under `lock`
        std::vector<std::shared_ptr<Shape>> alive;
        std::vector<std::shared_ptr<Shape>> spare;         // let go of and nobody looking: the next keyframe is written into one
        Tables::WalkSource source;
        uint32_t sourceSerial = 0;
        size_t spareCap = 2;                               // how many let-go keyframes are kept to be written over: more while the journey runs fast
        uint32_t stuckKey = kNone; juce::uint32 stuckSince = 0;   // a keyframe asked for again and again though one exists: it was lost, make another
    };

    void run() override;
    void giveBack (Osc&, const Shape*) noexcept;
    void empty (Osc&, int slot) noexcept;
    bool has (const Osc& s, uint32_t k) const noexcept   { return s.held[k % (uint32_t) kRing] != nullptr && s.key[k % (uint32_t) kRing] == k; }
    bool covered (const Osc&, double at) const noexcept;   // every keyframe a voice at `at` could read is on the ring
    static uint32_t roll (Osc&) noexcept;                  // a new place to set out from

    Osc oscs[kNumOscs];
    std::atomic<juce::uint32> lastTick { 0 };
    std::atomic<juce::uint32> alertUntil { 0 };
    juce::uint32 lastMade = 0;
    juce::CriticalSection lock;
    juce::CriticalSection serving;   // serve() one at a time: the maker's thread, or an offline render making its own
    juce::Random rng;
};

} // namespace stacks
