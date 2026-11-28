#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>
#include <vector>

#include "Parameters.h"
#include "Wavetable.h"

namespace stacks
{

// Life's supply of new shapes. Every oscillator's table starts on a ring of
// the three variants it was built with. While it plays, a background thread
// keeps making up new ones (Tables::buildVariant, from a number nobody has
// used before) and the audio thread puts each into a slot of the ring that no
// voice is reading. So the shape a table is wandering toward is always one it
// has never been, the ring never comes back round to where it was, and since
// nothing is swapped while it can be heard there is never a step.
//
// A hold (Freeze) names the two ideas an oscillator sits between. The ring is
// made to carry exactly those two, for whatever table the oscillator plays,
// and nothing new arrives until the hold is let go. An idea is only a number,
// so a hold saved with a patch comes back as the same shapes.
class LifeShapes : private juce::Thread
{
public:
    static constexpr int kRing = LifeRing::kSlots;
    static constexpr float kSpread = 0.5f;                  // a note sits up to this far ahead of the ring position (SynthVoice)
    static constexpr uint32_t kFixed = (uint32_t) Tables::kLifeVariants;   // ideas below this are a table's own three
    static constexpr uint32_t kNone = 0xffffffffu;

    // One made-up shape of one table. Never changes once made.
    struct Shape
    {
        uint32_t idea = 0;
        const TableRef* table = nullptr;
        uint32_t serial = 0;
        int frames = 0;
        std::vector<float> data;   // [frame][level][kStride]
    };

    LifeShapes();
    ~LifeShapes() override;

    void start();              // runs the maker on its own thread (the plug-in); without it, call serve() by hand (the tests)
    bool serve();              // one pass of the maker: takes back what the audio thread let go of, makes what is wanted; true if it made a shape
    void seed (juce::int64);   // repeatable ideas, for the tests
    void wake();               // message thread: something is about to be asked for (a hold was loaded), look often for a moment

    // ---- audio thread ----------------------------------------------------
    // Once a block per oscillator, then heartbeat() once. `table` is what the
    // oscillator plays (null: nothing to reshape, or Life is off, and the ring
    // lets go of everything it made). `pos` is Life's position on the ring;
    // `hold` (two ideas, or null) pins the ring between them at `holdT`.
    // Fills `out` for the voices and returns the position they should read at.
    float tick (int osc, const TableRef* table, float pos, const uint32_t* hold, float holdT, LifeRing& out) noexcept;
    void heartbeat (juce::uint32 nowMs) noexcept       { lastTick.store (nowMs, std::memory_order_release); }

    // ---- any thread ------------------------------------------------------
    uint32_t ideaShown (int osc, int slot) const noexcept;   // what a slot of the ring holds now

    // ---- message thread: what a wave display draws -------------------------
    struct Shown
    {
        float amt = 0.0f, t = 0.0f;
        uint32_t idea[2] { 0, 1 };
        std::shared_ptr<const Shape> made[2];   // null: one of the table's own three
        float read (const TableRef&, float level, float morph, float phase) const noexcept;
    };
    Shown shown (int osc, float pos, float amt) const;

    int shapesAlive() const;   // made shapes in existence (tests: nothing leaks)

private:
    static constexpr int kReturns = 32;
    static constexpr float kMargin = 0.1f;   // a slot this close behind or ahead of the readers is left alone, so a turn back never meets a swap

    struct Osc
    {
        Osc();
        // the audio thread's
        const TableRef* table = nullptr;
        uint32_t serial = 0;
        const Shape* held[kRing] {};          // null: the slot shows one of the table's own three
        uint32_t idea[kRing] {};
        bool heard[kRing] {};
        bool holding = false;
        // shared
        std::atomic<const TableRef*> wanted { nullptr };   // the table to make shapes of
        std::atomic<uint32_t> pin[2];                      // ideas a hold is waiting for, for slots 0 and 1
        std::atomic<bool> fresh { false };                 // new ideas are welcome
        std::atomic<const Shape*> ready { nullptr };       // the maker's latest, until the audio thread takes it
        std::atomic<uint32_t> shownIdea[kRing];
        juce::AbstractFifo returns { kReturns };
        const Shape* returned[kReturns] {};
        // the maker's, and the displays' under `lock`
        std::vector<std::shared_ptr<Shape>> alive;
    };

    void run() override;
    void giveBack (Osc&, const Shape*) noexcept;
    void empty (Osc&, int slot) noexcept;
    void install (Osc&, int slot, const Shape*) noexcept;
    static int slotToRenew (const Osc&, float pos) noexcept;
    static uint32_t standIn (int slot) noexcept        { static const uint32_t v[kRing] = { 0, 1, 2, 1 }; return v[slot]; }

    Osc oscs[kNumOscs];
    std::atomic<juce::uint32> lastTick { 0 };
    std::atomic<juce::uint32> alertUntil { 0 };
    juce::CriticalSection lock;
    juce::Random rng;
};

} // namespace stacks
