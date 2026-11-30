#include "LifeShapes.h"
#include <cmath>

namespace stacks
{

LifeShapes::Osc::Osc()
{
    for (auto& k : shownIdea) k.store (kNone, std::memory_order_relaxed);
}

LifeShapes::LifeShapes() : juce::Thread ("Cuttlefish Life"), rng (juce::Time::getHighResolutionTicks() ^ (juce::int64) (juce::pointer_sized_int) this)
{
    seed (rng.nextInt64());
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

// Every oscillator sets out from somewhere of its own, a long way from the others.
void LifeShapes::seed (juce::int64 s)
{
    rng.setSeed (s);
    for (auto& o : oscs)
    {
        o.dice = (uint32_t) rng.nextInt() | 1u;
        o.homeNow = roll (o);
        o.home.store (o.homeNow, std::memory_order_relaxed);
    }
}

uint32_t LifeShapes::roll (Osc& s) noexcept
{
    s.dice = s.dice * 1664525u + 1013904223u;
    return 4096u + (s.dice >> 2) % 0x3fff0000u;
}

void LifeShapes::wake()
{
    alertUntil.store (juce::Time::getMillisecondCounter() + 500, std::memory_order_relaxed);
    notify();
}

// Looks every few milliseconds while keyframes are being asked for (or a hold
// was just loaded: its shapes should be sounding already), now and then while
// Life is on but standing still, rarely otherwise.
void LifeShapes::run()
{
    while (! threadShouldExit())
    {
        const auto t = juce::Time::getMillisecondCounter();
        if (serve())
        {
            lastMade = t;
            continue;
        }
        bool wantedSomewhere = false;
        for (auto& s : oscs)
            wantedSomewhere = wantedSomewhere || s.wanted.load (std::memory_order_relaxed) != nullptr;
        const bool live = t - lastTick.load (std::memory_order_relaxed) < 500;
        const bool alert = (juce::int32) (alertUntil.load (std::memory_order_relaxed) - t) > 0;
        const bool busy = t - lastMade < 300;
        wait (! (wantedSomewhere && live) && ! alert ? 200 : alert || busy ? 2 : 20);
    }
}

// The maker. A table is only read while the audio thread has named it within
// the last half second: a replaced table outlives that by seconds (retireOld).
bool LifeShapes::serve()
{
    const juce::ScopedLock one (serving);
    bool made = false;
    const bool live = juce::Time::getMillisecondCounter() - lastTick.load (std::memory_order_acquire) < 500;
    for (auto& s : oscs)
    {
        // what the audio thread has let go of: kept to be written over, unless a display is still looking at it
        {
            int start1, size1, start2, size2;
            s.returns.prepareToRead (s.returns.getNumReady(), start1, size1, start2, size2);
            if (size1 + size2 > 0)
            {
                const juce::ScopedLock sl (lock);
                auto drop = [&s] (const Shape* gone)
                {
                    for (size_t i = 0; i < s.alive.size(); ++i)
                        if (s.alive[i].get() == gone)
                        {
                            if (s.alive[i].use_count() == 1 && s.spare.size() < s.spareCap)
                                s.spare.push_back (std::move (s.alive[i]));
                            s.alive.erase (s.alive.begin() + (std::ptrdiff_t) i);
                            break;
                        }
                };
                for (int i = 0; i < size1; ++i) drop (s.returned[start1 + i]);
                for (int i = 0; i < size2; ++i) drop (s.returned[start2 + i]);
            }
            s.returns.finishedRead (size1 + size2);
        }

        const TableRef* table = s.wanted.load (std::memory_order_acquire);
        if (table == nullptr && ! s.spare.empty())
        {
            const juce::ScopedLock sl (lock);
            s.spare.clear();   // nothing to drift: the memory goes back
            s.source = {};
        }
        if (! live || table == nullptr)
            continue;   // nobody is playing
        const juce::uint64 want = s.want.load (std::memory_order_acquire);
        const auto first = (uint32_t) (want & 0xffffffffu), home = (uint32_t) (want >> 32);
        if (first == kNone)
            continue;
        const uint32_t last = juce::jmin (first + (uint32_t) kRing - 1u, juce::jmax (first, s.wantTo.load (std::memory_order_acquire)));
        s.spareCap = (size_t) juce::jlimit (2, 12, (int) (last - first + 1u) / 2);

        // The first keyframe from there on that does not exist yet: not on the ring, and not made and on its way.
        uint32_t key = kNone;
        {
            const juce::ScopedLock sl (lock);
            for (uint32_t k = first; k <= last && key == kNone; ++k)
            {
                bool exists = false;
                for (const auto& a : s.alive)
                    if (a->idea == k && a->home == home && a->table == table && a->serial == table->serial) { exists = true; break; }
                if (! exists) key = k;
            }
        }
        // A keyframe the ring keeps asking for though one exists was lost on the way: after a third of a second, another.
        const auto nowMs = juce::Time::getMillisecondCounter();
        if (first != s.stuckKey) { s.stuckKey = first; s.stuckSince = nowMs; }
        else if (key != first && nowMs - s.stuckSince > 330) { key = first; s.stuckSince = nowMs; }
        if (key == kNone || s.arrivals.getFreeSpace() < 1)
            continue;

        std::shared_ptr<Shape> shape;
        if (! s.spare.empty())
        {
            shape = std::move (s.spare.back());
            s.spare.pop_back();
        }
        else
            shape = std::make_shared<Shape>();
        shape->idea = key;
        shape->home = home;
        shape->table = table;
        shape->serial = table->serial;
        shape->frames = table->frames;
        shape->data.resize ((size_t) table->frames * Tables::kLevels * Tables::kStride);
        if (s.sourceSerial != table->serial)
        {
            s.source = {};
            s.sourceSerial = table->serial;
        }
        shape->level.resize ((size_t) table->frames * (size_t) Tables::kLifeComp);
        Tables::buildVariant (table->data, table->frames, key, shape->data.data(), &s.source, home, shape->level.data());
        {
            const juce::ScopedLock sl (lock);
            s.alive.push_back (shape);
        }
        {
            int start1, size1, start2, size2;
            s.arrivals.prepareToWrite (1, start1, size1, start2, size2);
            if (size1 > 0)      s.arrived[start1] = shape.get();
            else if (size2 > 0) s.arrived[start2] = shape.get();
            s.arrivals.finishedWrite (size1 + size2);
        }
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
    jassert (size1 + size2 == 1);   // at most a ring and as many on their way exist at a time
    if (size1 > 0)      s.returned[start1] = shape;
    else if (size2 > 0) s.returned[start2] = shape;
    s.returns.finishedWrite (size1 + size2);
}

void LifeShapes::empty (Osc& s, int slot) noexcept
{
    giveBack (s, s.held[slot]);
    s.held[slot] = nullptr;
}

bool LifeShapes::covered (const Osc& s, double at) const noexcept
{
    const auto first = (uint32_t) std::floor (at), last = (uint32_t) std::floor (at + (double) kSpread) + 1u;
    for (uint32_t k = first; k <= last; ++k)
        if (! has (s, k)) return false;
    return true;
}

float LifeShapes::tick (int osc, const TableRef* table, float advance, float seconds, const Hold* hold, LifeRing& out, bool sounding, float* moved) noexcept
{
    if (moved != nullptr) *moved = 0.0f;
    auto& s = oscs[juce::jlimit (0, kNumOscs - 1, osc)];
    if (table != nullptr && (table->data == nullptr || table->frames <= 0))
        table = nullptr;

    // Another table (or none): a new journey, setting out from the table itself.
    if (table != s.table || (table != nullptr && table->serial != s.serial))
    {
        for (int i = 0; i < kRing; ++i) empty (s, i);
        if (s.placed)
        {
            s.homeNow = roll (s);   // and from somewhere it has not set out from before
            s.home.store (s.homeNow, std::memory_order_relaxed);
        }
        s.table = table;
        s.frames = table != nullptr ? table->frames : 0;   // kept here: journey() must not read a table that may be gone by the next block
        s.serial = table != nullptr ? table->serial : 0;
        s.placed = false;
        s.gain = 0.0f;
        s.quiet = 1.0f;
        s.want.store (kNone, std::memory_order_release);
        s.wanted.store (table, std::memory_order_release);
    }

    // Where the ring should be: where a hold says, or (new to this table) where its journey sets out.
    bool moving = false;
    if (table != nullptr)
    {
        const uint32_t holdKey = hold != nullptr ? juce::jmax (kFirstKey, hold->key) : 0u;
        const uint32_t home = hold != nullptr ? (hold->home == kNone ? holdKey : juce::jmin (hold->home, holdKey)) : s.homeNow;
        const double target = hold != nullptr ? (double) holdKey + (double) juce::jlimit (0.0f, 1.0f, hold->t) : (double) s.homeNow;
        if (! s.placed || home != s.homeNow || (hold != nullptr && std::abs (s.pos - target) > 1.0e-4))
        {
            if (s.placed && home == s.homeNow && covered (s, target))
                s.pos = target;                        // its keyframes are on the ring already (the button, pressed while it plays): just be there
            else if (s.gain <= 0.0f && s.quiet >= kQuiet)
            {
                for (int i = 0; i < kRing; ++i)        // nobody is reading the ring: it starts again there
                    if (s.held[i] != nullptr && (home != s.homeNow || (s.key[i] - (uint32_t) std::floor (target)) >= (uint32_t) kRing)) empty (s, i);
                s.homeNow = home;
                s.home.store (home, std::memory_order_relaxed);
                s.pos = target;
                s.placed = true;
            }
            else
                moving = true;                         // the ring eases out first, and moves when no voice hears it
        }
    }

    // The maker's latest go into their slots: each takes the place of the keyframe a ring's length behind
    // it, which nothing reads any more.
    {
        int start1, size1, start2, size2;
        s.arrivals.prepareToRead (s.arrivals.getNumReady(), start1, size1, start2, size2);
        auto take = [&] (const Shape* arrived)
        {
            bool kept = false;
            if (table != nullptr && s.placed && ! moving && arrived->table == s.table && arrived->serial == s.serial && arrived->home == s.homeNow)
            {
                const uint32_t k = arrived->idea;
                if (k - (uint32_t) std::floor (s.pos) < (uint32_t) kRing && ! has (s, k))
                {
                    const int slot = (int) (k % (uint32_t) kRing);
                    empty (s, slot);
                    s.held[slot] = arrived;
                    s.key[slot] = k;
                    kept = true;
                }
            }
            if (! kept)
                giveBack (s, arrived);
        };
        for (int i = 0; i < size1; ++i) take (s.arrived[start1 + i]);
        for (int i = 0; i < size2; ++i) take (s.arrived[start2 + i]);
        s.arrivals.finishedRead (size1 + size2);
    }

    // Keyframes the position has passed are never read again: their memory goes back to the maker.
    if (table != nullptr && s.placed && ! moving)
    {
        const auto passed = (uint32_t) std::floor (s.pos);
        for (int i = 0; i < kRing; ++i)
            if (s.held[i] != nullptr && passed - s.key[i] - 1u < 0x40000000u) empty (s, i);   // key < passed
    }

    if (table == nullptr)
    {
        for (auto& k : s.shownIdea) k.store (kNone, std::memory_order_relaxed);
        s.shownGain.store (0.0f, std::memory_order_relaxed);
        out = {};
        return 0.0f;
    }

    // Life moves on, as far as the keyframes that have arrived allow.
    const bool ready = s.placed && ! moving && covered (s, s.pos);
    if (ready && hold == nullptr && advance > 0.0f)
    {
        const auto first = (uint32_t) std::floor (s.pos);
        uint32_t have = 0;
        while (have < (uint32_t) kRing && has (s, first + have)) ++have;
        const double limit = (double) (first + have - 1u) - (double) kSpread - 1.0e-3;   // a voice half a step ahead still reads keyframes that are here
        const double before = s.pos;
        s.pos = juce::jmax (s.pos, juce::jmin (s.pos + (double) advance, limit));
        if (moved != nullptr) *moved = (float) (s.pos - before);
    }

    // In while its keyframes are here; out (quickly) before it is moved somewhere else.
    if (ready)  s.gain = sounding ? juce::jmin (1.0f, s.gain + seconds / kRise) : 1.0f;
    else        s.gain = juce::jmax (0.0f, s.gain - seconds / kFall);
    s.quiet = s.gain > 0.0f ? 0.0f : s.quiet + seconds;

    // What the maker should make: the first keyframe from here on that the ring is missing, and how far
    // ahead to go on from it. Three ahead for a journey at its usual pace; for a fast one, what two blocks
    // of it go through (the maker only works between blocks), and at least a thirtieth of a second's worth
    // (its thread is a patient one, and may be kept waiting that long).
    uint32_t need = kNone, upTo = 0;
    if (s.placed && ! moving)
    {
        const auto first = (uint32_t) std::floor (s.pos);
        const float going = juce::jmax (0.0f, advance);
        const int ahead = juce::jlimit (3, slotsFor (table->frames) - 1, (int) std::ceil (juce::jmax (2.0f * going, seconds > 0.0f ? going / seconds / 30.0f : 0.0f)) + 3);
        upTo = first + (uint32_t) ahead;
        for (uint32_t i = 0; i <= (uint32_t) ahead && need == kNone; ++i)
            if (! has (s, first + i)) need = first + i;
    }
    s.wantTo.store (upTo, std::memory_order_release);
    s.want.store (((juce::uint64) s.homeNow << 32) | need, std::memory_order_release);

    out.table = table;
    out.gain = s.gain;
    for (int i = 0; i < kRing; ++i)
    {
        out.slot[i] = s.held[i] != nullptr ? s.held[i]->data.data() : table->data;
        out.level[i] = s.held[i] != nullptr ? s.held[i]->level.data() : nullptr;
        s.shownIdea[i].store (s.held[i] != nullptr ? s.key[i] : kNone, std::memory_order_relaxed);
    }
    s.shownGain.store (s.gain, std::memory_order_relaxed);
    return (float) (s.pos - (double) kRing * std::floor (s.pos / (double) kRing));
}

bool LifeShapes::journey (int osc, double& moment, double& travelled) const noexcept
{
    const auto& s = oscs[juce::jlimit (0, kNumOscs - 1, osc)];
    if (s.table == nullptr || ! s.placed || s.frames <= 0)
        return false;
    const double step = Tables::walkStep (s.frames);
    moment = s.pos * step;
    travelled = juce::jmax (0.0, s.pos - (double) s.homeNow) * step;
    return true;
}

//==============================================================================
uint32_t LifeShapes::ideaShown (int osc, int slot) const noexcept
{
    return oscs[juce::jlimit (0, kNumOscs - 1, osc)].shownIdea[((slot % kRing) + kRing) % kRing].load (std::memory_order_relaxed);
}

uint32_t LifeShapes::homeKey (int osc) const noexcept
{
    return oscs[juce::jlimit (0, kNumOscs - 1, osc)].home.load (std::memory_order_relaxed);
}

float LifeShapes::gainShown (int osc) const noexcept
{
    return oscs[juce::jlimit (0, kNumOscs - 1, osc)].shownGain.load (std::memory_order_relaxed);
}

LifeShapes::Shown LifeShapes::shown (int osc, float pos, float amt) const
{
    Shown v;
    const auto& s = oscs[juce::jlimit (0, kNumOscs - 1, osc)];
    v.amt = amt * s.shownGain.load (std::memory_order_relaxed);
    pos -= (float) kRing * std::floor (pos / (float) kRing);
    int i0 = (int) pos;
    if (i0 >= kRing) i0 = kRing - 1;
    v.t = pos - (float) i0;
    const uint32_t home = s.home.load (std::memory_order_relaxed);
    const juce::ScopedLock sl (lock);
    for (int k = 0; k < 2; ++k)
    {
        v.idea[k] = s.shownIdea[(i0 + k) % kRing].load (std::memory_order_relaxed);
        if (v.idea[k] != kNone)
            for (const auto& shape : s.alive)
                if (shape->idea == v.idea[k] && shape->home == home) { v.made[k] = shape; break; }
    }
    return v;
}

float LifeShapes::Shown::read (const TableRef& table, float level, float morph, float phase) const noexcept
{
    const float a = Tables::read (table.data, table.frames, level, morph, phase);
    if (amt <= 0.001f)
        return a;
    float v[2];
    for (int k = 0; k < 2; ++k)
        v[k] = made[k] != nullptr && made[k]->table == &table && made[k]->serial == table.serial
                 ? Tables::read (made[k]->data.data(), table.frames, level, morph, phase) : a;
    return a + amt * (v[0] + t * (v[1] - v[0]) - a);
}

int LifeShapes::shapesAlive() const
{
    const juce::ScopedLock sl (lock);
    int n = 0;
    for (const auto& s : oscs) n += (int) (s.alive.size() + s.spare.size());
    return n;
}

} // namespace stacks
