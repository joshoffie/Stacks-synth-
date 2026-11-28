#include "LifeShapes.h"
#include <cmath>

namespace stacks
{

LifeShapes::Osc::Osc()
{
    for (int i = 0; i < kRing; ++i)
    {
        idea[i] = standIn (i);
        shownIdea[i].store (standIn (i), std::memory_order_relaxed);
    }
    pin[0].store (kNone, std::memory_order_relaxed);
    pin[1].store (kNone, std::memory_order_relaxed);
}

LifeShapes::LifeShapes() : juce::Thread ("Stacks Life"), rng (juce::Time::getHighResolutionTicks() ^ (juce::int64) (juce::pointer_sized_int) this)
{
}

LifeShapes::~LifeShapes()
{
    stopThread (4000);
}

void LifeShapes::start()
{
    if (! isThreadRunning())
        startThread (juce::Thread::Priority::low);
}

void LifeShapes::seed (juce::int64 s)
{
    rng.setSeed (s);
}

void LifeShapes::wake()
{
    alertUntil.store (juce::Time::getMillisecondCounter() + 500, std::memory_order_relaxed);
    notify();
}

// Looks often while a hold is waiting for its shapes (they should be sounding
// already), every 25 ms while Life is on and playing, rarely otherwise.
void LifeShapes::run()
{
    while (! threadShouldExit())
    {
        if (serve())
            continue;
        bool wantedSomewhere = false, held = false;
        for (auto& s : oscs)
        {
            wantedSomewhere = wantedSomewhere || s.wanted.load (std::memory_order_relaxed) != nullptr;
            held = held || s.pin[0].load (std::memory_order_relaxed) != kNone || s.pin[1].load (std::memory_order_relaxed) != kNone;
        }
        const auto t = juce::Time::getMillisecondCounter();
        const bool live = t - lastTick.load (std::memory_order_relaxed) < 500;
        const bool alert = (juce::int32) (alertUntil.load (std::memory_order_relaxed) - t) > 0;
        wait (alert || (held && live) ? 2 : wantedSomewhere && live ? 25 : 200);
    }
}

// The maker. A table is only read while the audio thread has named it within
// the last half second: a replaced table outlives that by seconds (retireOld).
bool LifeShapes::serve()
{
    bool made = false;
    const bool live = juce::Time::getMillisecondCounter() - lastTick.load (std::memory_order_acquire) < 500;
    for (auto& s : oscs)
    {
        // what the audio thread has let go of
        {
            int start1, size1, start2, size2;
            s.returns.prepareToRead (s.returns.getNumReady(), start1, size1, start2, size2);
            if (size1 + size2 > 0)
            {
                const juce::ScopedLock sl (lock);
                auto drop = [&s] (const Shape* gone)
                {
                    s.alive.erase (std::remove_if (s.alive.begin(), s.alive.end(), [gone] (const std::shared_ptr<Shape>& p) { return p.get() == gone; }), s.alive.end());
                };
                for (int i = 0; i < size1; ++i) drop (s.returned[start1 + i]);
                for (int i = 0; i < size2; ++i) drop (s.returned[start2 + i]);
            }
            s.returns.finishedRead (size1 + size2);
        }

        if (! live || s.ready.load (std::memory_order_acquire) != nullptr)
            continue;   // nobody is playing, or the last one has not been taken yet
        const TableRef* table = s.wanted.load (std::memory_order_acquire);
        if (table == nullptr)
            continue;

        uint32_t idea = kNone;
        for (int k = 0; k < 2 && idea == kNone; ++k)
            idea = s.pin[k].load (std::memory_order_acquire);    // what a hold is waiting for comes first
        if (idea == kNone)
        {
            if (! s.fresh.load (std::memory_order_relaxed))
                continue;
            do idea = (uint32_t) rng.nextInt(); while (idea < kFixed || idea == kNone);   // a number nobody has used: a new shape
        }

        auto shape = std::make_shared<Shape>();
        shape->idea = idea;
        shape->table = table;
        shape->serial = table->serial;
        shape->frames = table->frames;
        shape->data.resize ((size_t) table->frames * Tables::kLevels * Tables::kStride);
        Tables::buildVariant (table->data, table->frames, idea, shape->data.data());
        {
            const juce::ScopedLock sl (lock);
            s.alive.push_back (shape);
        }
        s.ready.store (shape.get(), std::memory_order_release);
        made = true;
    }
    return made;
}

//==============================================================================
void LifeShapes::giveBack (Osc& s, const Shape* shape) noexcept
{
    if (shape == nullptr)
        return;
    int start1, size1, start2, size2;
    s.returns.prepareToWrite (1, start1, size1, start2, size2);
    jassert (size1 + size2 == 1);   // at most a ring, one waiting and one being made exist at a time
    if (size1 > 0)      s.returned[start1] = shape;
    else if (size2 > 0) s.returned[start2] = shape;
    s.returns.finishedWrite (size1 + size2);
}

void LifeShapes::empty (Osc& s, int slot) noexcept
{
    giveBack (s, s.held[slot]);
    s.held[slot] = nullptr;
    s.heard[slot] = false;
}

void LifeShapes::install (Osc& s, int slot, const Shape* shape) noexcept
{
    empty (s, slot);
    s.held[slot] = shape;
    s.idea[slot] = shape->idea;
}

// A slot no voice is reading (with room either side) whose shape has been
// heard, or is still one of the table's own three: the next one ahead first.
int LifeShapes::slotToRenew (const Osc& s, float pos) noexcept
{
    const int first = (int) std::floor (pos - kMargin), last = (int) std::floor (pos + kSpread + kMargin) + 1;
    bool used[kRing] {};
    for (int i = first; i <= last; ++i) used[((i % kRing) + kRing) % kRing] = true;
    for (int step = 1; step <= kRing; ++step)
    {
        const int i = (((last + step) % kRing) + kRing) % kRing;
        if (! used[i] && (s.heard[i] || s.held[i] == nullptr))
            return i;
    }
    return -1;
}

float LifeShapes::tick (int osc, const TableRef* table, float pos, const uint32_t* hold, float holdT, LifeRing& out) noexcept
{
    auto& s = oscs[juce::jlimit (0, kNumOscs - 1, osc)];
    if (table != nullptr && (table->data == nullptr || table->fixed == nullptr || table->frames <= 0))
        table = nullptr;

    // Another table (or none): its ring starts from the three it was built with.
    if (table != s.table || (table != nullptr && table->serial != s.serial))
    {
        for (int i = 0; i < kRing; ++i) { empty (s, i); s.idea[i] = standIn (i); }
        s.pin[0].store (kNone, std::memory_order_release);
        s.pin[1].store (kNone, std::memory_order_release);
        s.table = table;
        s.serial = table != nullptr ? table->serial : 0;
        s.wanted.store (table, std::memory_order_release);
    }
    if (table == nullptr)
    {
        if (auto* waiting = s.ready.load (std::memory_order_acquire))   // made for a table that is no longer played
        {
            giveBack (s, waiting);
            s.ready.store (nullptr, std::memory_order_release);
        }
        s.fresh.store (false, std::memory_order_relaxed);
        s.holding = false;
        out = {};
        return pos;
    }

    // A hold: the ring carries its two ideas side by side, and sits between them.
    if (hold != nullptr)
    {
        int at = -1;
        for (int i = 0; i < kRing && at < 0; ++i)
            if (s.idea[i] == hold[0] && s.idea[(i + 1) % kRing] == hold[1]) at = i;
        if (at < 0)
        {
            at = 0;
            for (int k = 0; k < 2; ++k)
            {
                empty (s, k);
                s.idea[k] = hold[k];
                s.pin[k].store (hold[k] < kFixed ? kNone : hold[k], std::memory_order_release);   // the table's own three are already here
            }
        }
        pos = (float) at + juce::jlimit (0.0f, 1.0f, holdT);
    }
    else if (s.holding)   // let go: whatever it was still waiting for is no longer needed
    {
        for (int k = 0; k < 2; ++k)
            if (s.pin[k].exchange (kNone, std::memory_order_acq_rel) != kNone)
                s.idea[k] = standIn (k);
    }
    s.holding = hold != nullptr;

    // The maker's latest.
    if (auto* shape = s.ready.load (std::memory_order_acquire))
    {
        bool done = false;
        if (shape->table != s.table || shape->serial != s.serial)
        {
            giveBack (s, shape);
            done = true;
        }
        else
        {
            for (int k = 0; k < 2 && ! done; ++k)
                if (s.pin[k].load (std::memory_order_relaxed) == shape->idea)
                {
                    install (s, k, shape);   // what a hold asked for goes in at once: it is the shape that should be sounding
                    s.pin[k].store (kNone, std::memory_order_release);
                    done = true;
                }
            if (! done)
            {
                if (s.pin[0].load (std::memory_order_relaxed) != kNone || s.pin[1].load (std::memory_order_relaxed) != kNone)
                {
                    giveBack (s, shape);     // make room for the shapes the hold asked for
                    done = true;
                }
                else if (hold == nullptr)
                {
                    const int slot = slotToRenew (s, pos);
                    if (slot >= 0) { install (s, slot, shape); done = true; }
                }
            }
        }
        if (done)
            s.ready.store (nullptr, std::memory_order_release);
    }

    // What is read this block has been heard; hand the ring to the voices.
    const int first = (int) std::floor (pos), last = (int) std::floor (pos + (hold != nullptr ? 0.0f : kSpread)) + 1;
    for (int i = first; i <= last; ++i) s.heard[((i % kRing) + kRing) % kRing] = true;

    const size_t span = (size_t) table->frames * Tables::kLevels * Tables::kStride;
    out.table = table;
    for (int i = 0; i < kRing; ++i)
    {
        const uint32_t own = s.idea[i] < kFixed ? s.idea[i] : standIn (i);   // a shape still being made: one of the table's own stands in
        out.slot[i] = s.held[i] != nullptr ? s.held[i]->data.data() : table->fixed + (size_t) own * span;
        s.shownIdea[i].store (s.held[i] != nullptr ? s.idea[i] : own, std::memory_order_relaxed);
    }
    s.fresh.store (hold == nullptr, std::memory_order_relaxed);
    return pos;
}

//==============================================================================
uint32_t LifeShapes::ideaShown (int osc, int slot) const noexcept
{
    return oscs[juce::jlimit (0, kNumOscs - 1, osc)].shownIdea[((slot % kRing) + kRing) % kRing].load (std::memory_order_relaxed);
}

LifeShapes::Shown LifeShapes::shown (int osc, float pos, float amt) const
{
    Shown v;
    v.amt = amt;
    pos -= (float) kRing * std::floor (pos / (float) kRing);
    int i0 = (int) pos;
    if (i0 >= kRing) i0 = kRing - 1;
    v.t = pos - (float) i0;
    const auto& s = oscs[juce::jlimit (0, kNumOscs - 1, osc)];
    const juce::ScopedLock sl (lock);
    for (int k = 0; k < 2; ++k)
    {
        v.idea[k] = s.shownIdea[(i0 + k) % kRing].load (std::memory_order_relaxed);
        if (v.idea[k] >= kFixed)
            for (const auto& shape : s.alive)
                if (shape->idea == v.idea[k]) { v.made[k] = shape; break; }
    }
    return v;
}

float LifeShapes::Shown::read (const TableRef& table, float level, float morph, float phase) const noexcept
{
    const float a = Tables::read (table.data, table.frames, level, morph, phase);
    if (amt <= 0.001f)
        return a;
    const size_t span = (size_t) table.frames * Tables::kLevels * Tables::kStride;
    float v[2];
    for (int k = 0; k < 2; ++k)
    {
        if (made[k] != nullptr && made[k]->table == &table && made[k]->serial == table.serial)
            v[k] = Tables::read (made[k]->data.data(), table.frames, level, morph, phase);
        else if (idea[k] < kFixed && table.fixed != nullptr)
            v[k] = Tables::read (table.fixed + (size_t) idea[k] * span, table.frames, level, morph, phase);
        else
            v[k] = a;
    }
    return a + amt * (v[0] + t * (v[1] - v[0]) - a);
}

int LifeShapes::shapesAlive() const
{
    const juce::ScopedLock sl (lock);
    int n = 0;
    for (const auto& s : oscs) n += (int) s.alive.size();
    return n;
}

} // namespace stacks
