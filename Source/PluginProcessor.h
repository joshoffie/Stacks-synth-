#pragma once

#include <JuceHeader.h>

#include "Parameters.h"
#include "Wavetable.h"
#include "SynthVoice.h"
#include "Taste.h"
#include "Patch.h"
#include "LfoTable.h"
#include "PatchGenerator.h"
#include "QuickTweak.h"
#include "Effects.h"
#include "Arpeggiator.h"
#include "Sampler.h"
#include "ai/ModelManager.h"
#include "Life.h"
#include "LifeShapes.h"
#include "ai/LlamaBackend.h"

namespace stacks
{

// Everything the AI Lab panel shows. Message thread only.
struct LabState
{
    int generation = 0;
    std::vector<Patch> candidates;              // the current batch
    struct Generation { std::vector<Patch> candidates; Patch seed; bool seedIsPatch = false; int generation = 0; std::vector<std::pair<int, int>> parents; };
    std::vector<std::pair<int, int>> currentParents;   // the tree nodes the batch in progress grew from (generation index, candidate)
    std::vector<Generation> history;            // earlier batches, for "back"
    Patch seed;                                 // what this generation grew from (the Garden's centre)
    bool seedIsPatch = false;                   // a real sound you can hear again, not just a "fresh ideas" label
    int auditioned = -1;                        // index into candidates currently loaded
    bool generating = false;
    juce::String status;
    float progress = -1.0f;                     // 0..1 toward the next AI patch, -1 = unknown/idle
    juce::String explanation, modelExplanation; // quick tips, and the model's streamed explanation
    juce::String explanationKey;                // which sound they describe
    bool explaining = false;
    bool tweaking = false;                      // a quick tweak is with the model
    int tweakSerial = 0;                        // bumps when a tweak lands (or fails), so the panels can flash
    std::vector<int> tweakedParams;             // what the last tweak moved
    juce::String progressDetail;                // what the model is doing right now
    juce::StringArray liveWrites;               // the last settings written for the sound in progress, as shown text ("Cutoff 1.2 kHz")
    std::map<int, float> writtenValues;         // parameter index -> value the engine just wrote, so knobs can move to it
    std::array<WaveSpec, kNumOscs> writtenWaves; // the designed tables as they arrive, so the wave displays can draw them
    float lastVariation = 0.5f;                 // the Variation the batch in progress was asked for (the tuning rig logs it)
    int treeSerial = 0;                         // bumps whenever the family tree is replaced by another one (a new sound, a loaded one, Start over): places in the old tree mean nothing in the new
};

enum class EngineKind { Random, Ollama, Builtin };

struct EngineChoice
{
    EngineKind kind = EngineKind::Random;
    juce::String model;                         // Ollama model name ("qwen3:8b") or built-in model id ("qwen3-4b")
    bool operator== (const EngineChoice& o) const { return kind == o.kind && model == o.model; }
};

class StacksAudioProcessor : public juce::AudioProcessor,
                             private juce::Timer,
                             private juce::AudioProcessorParameter::Listener,
                             private juce::AudioProcessorValueTreeState::Listener,
                             private juce::ValueTree::Listener,
                             private juce::MidiKeyboardState::Listener,
                             private juce::AsyncUpdater
{
public:
    StacksAudioProcessor();
    ~StacksAudioProcessor() override;

    //==========================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                        { return true; }

    const juce::String getName() const override            { return JucePlugin_Name; }
    bool acceptsMidi() const override                      { return true; }
    bool producesMidi() const override                     { return false; }
    bool isMidiEffect() const override                     { return false; }
    double getTailLengthSeconds() const override           { return 6.0; }

    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram (int) override                  {}
    const juce::String getProgramName (int) override       { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //==========================================================================
    juce::AudioProcessorValueTreeState apvts;
    juce::MidiKeyboardState keyboardState;
    // The keys. Whatever plays a note (the host, a MIDI keyboard, the on-screen keys, the computer
    // keyboard) joins one stream on the audio thread, in order and never dropped, and what the on-screen
    // keyboard draws as pressed is read back from that stream: a key is down on screen exactly when the
    // engine has it down.
    bool keyIsDown (int note) const noexcept               { return keysShown[(size_t) juce::jlimit (0, 127, note)].load (std::memory_order_relaxed) != 0; }
    bool voiceSounding (int note, bool withKeyDown = false) const;   // for the checks, with the audio not running: is any voice playing this note (at all, or with its key still down)

    //==========================================================================
    // Lab API — call from the message thread. Changes are announced through
    // labBroadcaster so the editor can repaint.
    const LabState& lab() const                            { return labState; }
    juce::ChangeBroadcaster labBroadcaster;

    void requestNewBatch (const juce::String& hint, float variation, const juce::String& displayName = {});
    void requestFromKind (const juce::String& kind);   // home screen: "Pad", "Keys", "Bass"... becomes a brief of its own
    void requestEvolve (const juce::String& hint, float variation);
    void requestEvolveFrom (const Patch& parent, const juce::String& hint, float variation); // "plant" one candidate
    void requestGrowFrom (const std::vector<std::pair<int, int>>& treeNodes, float variation);   // one or several tree nodes as parents
    const Patch* patchAt (int generation, int candidate) const;
    void loadLabJsonForTools (const juce::String& json);   // tools only: a lab state (generations, tree) from JSON   // a tree node's patch (candidate -1 = that generation's seed), null if gone
    void cancelGeneration();
    void goBackGeneration();

    // While a sound is being written: the value the engine just wrote for a
    // setting (the displays draw it alongside the knobs), or `fallback` when it
    // has not written that one; and the designed table it wrote for an oscillator.
    float writtenOr (int paramIndex, float fallback) const;
    const WaveSpec* writtenWave (int osc) const;
    void audition (int candidateIndex);
    void auditionSeed();                                   // hear the parent of this generation again
    void auditionFromTree (int generation, int candidate); // any node of the family tree (candidate -1 = that generation's seed)

    // Dragging a leaf: hear a blend between the seed (t = 0) and that candidate (t = 1), or
    // an exaggeration past it. commit keeps the blend as the candidate itself.
    void morphCandidate (int index, float t);
    void commitMorph (int index, float t);

    // Why it sounds like this: quick tips at once, then the model's explanation streams in.
    void explainCurrentPatch();
    juce::String currentExplanationKey() const;

    // Quick tweak: a few words ("slightly brighter", "more reverb") change the
    // playing sound in place. Plain words act at once; anything else goes to the
    // model and lands a moment later. One undo step either way.
    void quickTweak (const juce::String& request);
    // The simple screen's two buttons: reshape the playing sound's envelopes into a pluck (a quick
    // start, a short ring, nothing held) or a pad (a slow start, held, a long tail). One undo step.
    void makeItA (const juce::String& shape);              // "pluck" or "pad"

    // Wipes the Lab: every generation, the history and the garden. The playing
    // sound and the saved presets stay (and every batch is still on disk under
    // historyRoot()).
    void clearLab();

    // The tuning rig - not a feature. On only when ~/Library/Application Support/
    // Cuttlefish/tuning.on exists; nothing in the UI can switch it on. Keys 1 to 5
    // rate the playing sound (1 trash, 3 fine, 5 whoa); every rating and every finished
    // batch is appended to ratings/<host>-<date>.jsonl, which `StacksTests
    // --ratings` reads. The findings become guards, prompt lines and recipe
    // weights in the next build; the shipped plug-in never learns at runtime.
    bool tuningMode() const                                { return tuning; }
    // Taste: what the player's ratings have taught this copy. Every generation request carries it.
    const TasteProfile& tasteProfile() const               { return taste; }
    const TasteProfile& tasteForNextBatch();               // the profile a generation starting now gets: re-read first if another open copy of Cuttlefish rated or forgot since
    void forgetRatings();                                  // Settings > Start over: the logs move to a Forgotten folder, the profile is empty again
    void rateCurrent (int verdict);                        // 1 trash .. 3 fine .. 5 whoa
    struct Rating { int verdict = 0; double atMs = 0.0; };
    Rating lastRating() const                              { return lastRatingMade; }
    int ratingsThisSession() const                         { return ratedThisSession; }
    static juce::File ratingsFolder();

    // Tags on the playing sound and on saved files
    const juce::StringArray& currentTags() const           { return patchTags; }
    void setCurrentTags (const juce::StringArray&);
    void setFileTags (const juce::File&, const juce::StringArray&);

    // Library: your saved patches, in your folders. The heart saves a sound
    // into the open folder (if it isn't saved yet) and marks it a favourite.
    static juce::File libraryRoot();
    static juce::String fileNameFor (const juce::String& name);   // a sound's or folder's name as a file name that stays inside its folder
    static bool holdsNoSounds (const juce::File& folderOrFile);   // the library's sample, ratings and skin folders, and the theme file: never listed, opened or rewritten as sounds
    static juce::File historyRoot();                       // auto-saved generations, outside the library
    juce::File libraryFolder() const                       { return currentFolder; }
    void setLibraryFolder (const juce::File&);
    juce::File savePatchToLibrary (Patch&, const juce::File& folder, const juce::var& tree = juce::var()); // sets patch.filePath, returns the file; the tree is saved inside the preset
    juce::File savePreset (const juce::String& name, const juce::File& folder, bool asNewFile = false); // the playing sound, exactly as it is
    bool currentIsEdited() const;                          // knobs differ from the loaded preset file
    std::vector<juce::File> libraryFolders() const;        // root first, then every subfolder
    void toggleFavourite (int candidateIndex);             // flip the heart on a candidate
    void favouriteCurrent();                               // flip the heart on the playing sound
    bool currentIsFavourite() const                        { return patchFavourite; }
    void toggleFavouriteFile (const juce::File&);          // a saved patch: flip the heart in its file
    bool loadLibraryPatch (const juce::File&);             // audition a saved patch; its tree (the runs that made it) comes with it
    void startFreshTree();                                 // a new sound starts with an empty tree

    Patch currentPatch() const;                            // what is loaded right now, including knob tweaks
    void applyPatch (const Patch&);
    const juce::String& currentPatchName() const           { return patchName; }
    const juce::String& currentPatchFile() const           { return patchFile; }   // the library file the playing sound was loaded from or saved to (empty: none)
    void setCurrentPatchName (const juce::String& name);

    // Engine selection (persisted in the user's settings, shared by all instances)
    EngineChoice engine() const                            { return engineChoice; }
    void setEngine (const EngineChoice&);
    juce::String engineName() const;
    const juce::StringArray& ollamaModels() const          { return knownOllamaModels; }
    void refreshOllamaModels();                            // async; broadcasts when done

    // Built-in models (run inside the plug-in with llama.cpp)
    const std::vector<ModelInfo>& builtInModels() const    { return knownModels; }
    void refreshModels();
    bool startModelDownload (const juce::String& modelId); // false if one is already running
    bool startModelDownload (const ModelInfo&);           // any GGUF, e.g. one you pasted a URL for
    void cancelDownload();
    bool isDownloading() const                             { return downloader != nullptr && downloader->isRunning(); }
    bool isBusy() const                                    { return labState.generating || isDownloading(); }

    // First-visit tours, one per screen ("home", "results", "synth"), remembered across launches and instances.
    // The window's scale, 0.6..1.5 of the 1500 x 860 design; 0 = fit the screen. Remembered per user.
    float uiScale() const;
    void setUiScale (float scaleOrZero);

    bool helpTips() const;                  // the ? in the header: tips on hover
    void setHelpTips (bool);
    bool audioRunning() const               { return juce::Time::getMillisecondCounter() - lastBlockMs.load (std::memory_order_relaxed) < 400; }
    // Life's hold on the tables' shapes right now, for the wave displays (0 when Life is Off or the audio is stopped).
    float lifeShapeAmount() const           { return audioRunning() ? lifeShapeAmtShown.load (std::memory_order_relaxed) : 0.0f; }
    float lifeShapePosition (int osc) const { return lifeShapePosShown[(size_t) juce::jlimit (0, kNumOscs - 1, osc)].load (std::memory_order_relaxed); }
    LifeShapes::Shown lifeShown (int osc) const   { return lifeShapes.shown (osc, lifeShapePosition (osc), lifeShapeAmount()); }   // the shape an oscillator's voices read now, for its display
    // Freeze: holds the tables' shapes exactly where Life has them now (the two
    // shapes each oscillator sits between, how far between, and where the
    // Morphs and A's warp have drifted to), while the rest of Life goes on.
    // Kept in the state tree, so it is saved with the project and the patch.
    bool lifeFrozen() const;
    void seedLife (juce::int64 seed);   // for the checks, before anything plays: the same journey every time
    void setLifeFrozen (bool);
    int synthRowsMask() const;              // which Synth sections are on show (bit per row); 0 = all
    void setSynthRowsMask (int mask);

    bool tourSeen (const juce::String& screen) const;
    void markTourSeen (const juce::String& screen);
    void resetTours();
    std::shared_ptr<LlmBackend> aiBackend() const          { return activeBackend; }   // null with the random engine

    // Undo / redo over whole sounds: every load, drag and knob gesture leaves a snapshot.
    void undo();
    void redo();
    bool canUndo() const                                   { return ! undoStack.empty(); }
    bool canRedo() const                                   { return ! redoStack.empty(); }
    void pushUndoSnapshot();                               // before a change made outside applyPatch (a dragged chain, a sample)

    // Which knobs Life may move: its usual ones unless the player says otherwise (right-click a knob). A
    // setting of this copy of Cuttlefish, not of a sound: it holds for every sound and every open instance.
    bool lifeCanMove (int paramIndex) const                { return Life::canMove (paramIndex); }
    bool lifeMoves (int paramIndex) const                  { return paramIndex >= 0 && paramIndex < kNumParams && lifeMay[(size_t) paramIndex].load (std::memory_order_relaxed) != 0; }
    void setLifeMoves (int paramIndex, bool);
    bool lifeKnobsAreUsual() const;                        // nothing taken from Life and nothing given to it
    void resetLifeKnobs();                                 // back to its usual ones
    void seedLifeKnobs (const juce::String& choices);      // for the checks: these choices in this copy only, nothing read from or written to the settings

    // Calm mode: no live knob markers or LFO playhead. Persisted.
    bool calmMode() const                                  { return calm; }
    void setCalmMode (bool);

    // MPE: per-note pitch bend (48 semitones on channels 2-16), pressure and slide (CC74). Persisted.
    bool supportsMPE() const override                      { return true; }
    bool mpeMode() const                                   { return mpe; }
    void setMpeMode (bool);

    // Audition previews: clicking a patch (library row, leaf, card, seed) plays a
    // short phrase suited to its category, so browsing needs no keyboard. Persisted.
    // MTS-ESP microtuning (ODDSound): automatic whenever a master is running on this machine.
    bool mtsConnected() const                              { return voiceContext.mts != nullptr && MTS_HasMaster (voiceContext.mts); }
    juce::String mtsScaleName() const                      { return mtsConnected() ? juce::String (MTS_GetScaleName (voiceContext.mts)) : juce::String(); }

    bool previewOnClick() const                            { return previewClicks; }
    void setPreviewOnClick (bool);
    void playPreview (const Patch&);                       // queues the phrase for the audio thread
    void hardCut()                                         { hardCutPending.store (true, std::memory_order_release); }   // kill voices and tails now

    // The sample oscillator's file: copied into ~/Music/Cuttlefish Patches/Samples, stored with the patch.
    const SampleBank& sampleBank() const                   { return samples; }
    bool importSample (const juce::File&, juce::String& error);
    void clearSample();
    static juce::File samplesDirectory();

    // Sample-to-patch: analyse a recording, load an imitation of it as the current
    // sound and return the brief for the model to evolve from. False with an error.
    bool recreateFromAudio (const juce::File&, juce::String& brief, juce::String& error);

    // Song mode: analyse a whole track (tempo, key, where the mix has room) into a
    // brief for a fresh batch, and put the audition phrases in its key.
    bool designForSong (const juce::File&, juce::String& brief, juce::String& error);
    // Either of the above on a background thread, then the matching batch request; the strip reports progress and errors.
    void analyseAudioAsync (const juce::File&, float variation);
    static bool looksLikeASong (const juce::File&);     // longer than 20 seconds
    int previewRoot() const                                { return previewRootNote; }

    // Let the generators invent new wavetables ("Custom") instead of only picking built-ins. Persisted.
    bool designWavetables() const                          { return designWaves; }
    void setDesignWavetables (bool);
    const WaveSpec& customWave (int osc) const             { return customSpecs[juce::jlimit (0, kNumOscs - 1, osc)]; }

    static constexpr int kBatchSize = 10;
    static constexpr int kAiPatchesPerBatch = 5;           // the rest are instant Random variations

    // Modulation connections (message thread). Returns the slot used, or -1.
    int addModulation (int source, int target, float amount = 0.3f);
    void clearModulation (int slot);
    int findModulation (int source, int target) const;
    struct Modulation { int slot, source; float amount; };
    // The parameter's value as the effects see it this block: base plus the
    // free-running sources (LFOs, wheel, aftertouch). Drives the live markers.
    float liveValue (int paramIndex) const                  { return liveValues[(size_t) juce::jlimit (0, kNumParams - 1, paramIndex)].load (std::memory_order_relaxed); }
    std::vector<int> modulationsFor (int source) const;      // slots using this source
    std::vector<Modulation> modulationsOnParam (int paramIndex) const;
    void setModulationAmount (int slot, float amount);       // from a ring drag

    // Imported wavetables ("User 1-4")
    static juce::File wavetablesDirectory();
    const UserWavetables& userWavetables() const           { return userWaves; }
    const WavetableBank& builtInWavetables() const         { return *bank; }
    juce::String userWaveName (int slot) const             { return userWaves.name (slot); }
    bool importWavetable (const juce::File&, int slot, juce::String& error); // copies into the folder, loads, names the slot
    int firstFreeUserSlot() const;

    // The last few thousand output samples (mono), for the scope. Any thread may read.
    void copyRecentOutput (float* dest, int count) const;
    void copyRecentDry (float* dest, int count) const;    // the synth before the effects, for the tuner
    int lastPlayedNote() const;                          // MIDI note of the most recent key, -1 if none yet

    // Puts the playing patch in tune without changing its character; returns what changed.
    // `measuredCents` is what the tuner hears off right now (0 if unknown).
    juce::String autoTune (float measuredCents);

    // Drawn LFO shapes and the tables the UI can display
    LfoPoints lfoPoints (int k) const;
    void setLfoPoints (int k, const LfoPoints&);
    static constexpr int kSeqMaxSteps = 16;
    std::vector<float> sequence() const;                 // the lane, kSeqMaxSteps values -1..1
    void setSequence (const std::vector<float>&);         // message thread; stored with the patch
    int sequencerStep() const                              { return seqStepIndex.load (std::memory_order_relaxed); }   // for the playhead
    const LfoTable& lfoTable (int k) const                  { return lfoTables.get (k); }
    float lfoDisplayPhase (int k) const                     { return lfoPhaseForDisplay[k].load(); }

private:
    void startGeneration (GenerationRequest);
    void addLiveWrites (int token, const juce::StringArray& idValuePairs);   // message thread: the settings just written
    void autoSaveGeneration();                             // every finished batch lands in Library/Generations
    void addCandidate (int token, Patch);
    void setStatus (int token, const juce::String&);
    void setProgress (int token, float fraction, const juce::String& detail);
    void finishGeneration (int token);
    void loadEngineFromSettings();
    void rebuildGenerator();
    void timerCallback() override;                         // frees an idle built-in model
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int, bool gestureIsStarting) override;
    void parameterChanged (const juce::String&, float) override;
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void handleAsyncUpdate() override;                     // rebuilds LFO tables on the message thread
    void rebuildLfoTables();
    void reloadUserWaves();                                // loads whatever the state tree names
    void reloadCustomWaves();                              // builds the patch's designed tables from the state tree
    void attachStateListeners();
    void applyGlobalModulation();                          // modulated copy of the params for the effects
    juce::String labToJson() const;
    juce::var treeToVar() const;                 // the family tree alone: generations, parents, the current batch
    void treeFromVar (const juce::var&);
    void pruneTreeToLastRoot();                  // only the current line of work stays
    void labFromJson (const juce::String&);
    void processEffects (juce::AudioBuffer<float>&);

    // Synth engine
    juce::SharedResourcePointer<WavetableBank> bank;      // built once, shared by all instances
    UserWavetables userWaves;                             // per instance, named in the state tree
    WaveSpec customSpecs[kNumOscs];
    SampleBank samples;
    std::atomic<float> seqStepValue[kSeqMaxSteps] {};
    std::atomic<int> seqStepIndex { 0 };
    double seqFreePhase = 0.0;                              // steps, when the host is not running
    float seqSmoothed = 0.0f;
    void reloadSequence();
    juce::String loadedSampleFile;                         // what the bank holds, to skip reloads
    void reloadSample();                              // what the Custom slots were built from
    bool designWaves = true;
    SynthParams params;                                   // base values this block
    Life life;                                            // the Life layer's offsets go into `params` each block
    SynthParams fxParams;                                 // base + global modulation, read by the effects
    std::array<std::atomic<float>, kNumParams> liveValues {};
    std::atomic<float> lifeShapeAmtShown { 0.0f };
    std::array<std::atomic<float>, kNumOscs> lifeShapePosShown {};
    std::array<std::atomic<juce::uint8>, kNumParams> lifeMay {};   // the knobs Life may move, read by the audio thread
    void loadLifeKnobs (const juce::String& choices);              // "id=1;id=0": what the player changed from the usual
    bool lifeKnobsFixed = false;                                   // seedLifeKnobs: this copy keeps its own
    std::array<std::atomic<float>, Life::kTargets> lifeOffsetShown {};   // where Life has each of its knobs now, for Freeze to catch
    LifeShapes lifeShapes;                                // makes new shapes for the tables while they play
    struct LifeHold { bool on = false; uint32_t key[kNumOscs] {}, home[kNumOscs] {}; float t[kNumOscs] {}; float offset[Life::kTargets] {}; };   // per oscillator: the keyframe its table's journey has reached, how far past it, and where the journey set out; where every knob was
    static LifeHold parseLifeHold (const juce::String& json);
    void reloadLifeHold();                                // the state tree's hold, handed to the audio thread
    LifeHold lifeHold;                                    // the audio thread's
    LifeHold lifeHoldPending;                             // the message thread's latest, under the lock
    juce::SpinLock lifeHoldLock;
    std::atomic<int> lifeHoldSerial { 0 };
    int lifeHoldSeen = 0;
    juce::String lifeHoldJson;                            // what lifeHoldPending was read from
    std::atomic<juce::uint32> lastBlockMs { 0 };   // when audio last ran, so the UI knows the live values are fresh
    VoiceContext voiceContext;
    LfoTableBank lfoTables;
    float lfoPhase[kNumLfos] {}, lfoHeld[kNumLfos] {};
    std::atomic<float> lfoPhaseForDisplay[kNumLfos] {};
    juce::Random lfoRng;
    std::array<std::atomic<float>*, kNumParams> rawParams {};
    juce::Synthesiser synth;

    // Master effects
    Arpeggiator arp;
    DistortionFx distortion;
    EqFx eq;
    CompressorFx compressor;
    ChorusFx chorus;
    DelayFx delay;
    ReverbFx reverb;
    HyperFx hyper;
    TapeFx tape;
    juce::AudioBuffer<float> fxBuffer;                    // stereo scratch when the host gives us mono
    static constexpr int kScopeSize = 8192;
    std::array<float, kScopeSize> scopeRing {};
    std::atomic<int> scopeWrite { 0 };
    std::array<float, kScopeSize> dryRing {};
    std::atomic<int> dryWrite { 0 };
    juce::SmoothedValue<float> masterGain;
    double currentSampleRate = 44100.0;
    int preparedBlockSize = 512;                          // the effects are sized for this; bigger host blocks are processed in pieces
    double currentBpm = 120.0;

    // Lab
    std::shared_ptr<PatchGenerator> randomGenerator;
    std::shared_ptr<PatchGenerator> generator;             // what the buttons use (may be the random one)
    EngineChoice engineChoice;
    juce::StringArray knownOllamaModels;
    std::vector<ModelInfo> knownModels;
    std::shared_ptr<LlamaBackend> builtInBackend;          // kept across engine rebuilds so the model stays loaded
    std::shared_ptr<LlmBackend> activeBackend;             // whichever model the engine uses right now
    std::optional<GenerationRequest> pendingRequest;       // runs once a missing model has downloaded
    void dropPendingTweak();                               // a tweak still with the model was for the sound before this one
    void matchAuditionedToLoaded();                        // after undo and redo: which block, if any, is the sound now loaded
    bool calm = false;
    bool mpe = false;
    bool previewClicks = true;
    struct PreviewPhrase { int notes[3] { -1, -1, -1 }; int lengthSamples = 0; };
    PreviewPhrase previewRequest;                          // message thread writes, then sets previewPending
    std::atomic<bool> previewPending { false };
    std::atomic<bool> hardCutPending { false };            // a new sound was picked: silence the old one at the next block
    int previewNotes[3] { -1, -1, -1 };                    // audio thread: what is sounding now
    int previewRootNote = 60;                               // C by default; a song's key after song mode
    int previewRemaining = 0;
    static constexpr int kPreviewChannel = 16;             // a preview's notes keep to a channel of their own, so one ending never lets go of a key the player is holding

    // ---- the keys ------------------------------------------------------------
    void handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    struct KeyEvent { juce::uint8 note = 0, channel = 1, velocity = 0; bool on = false; juce::uint32 at = 0; };
    static constexpr int kKeyQueue = 512;
    void pushKey (const KeyEvent&);                        // message thread: a key pressed or let go on screen or on the computer keyboard
    void takeKeys (juce::MidiBuffer&);                     // audio thread: those join the stream, every one, in order
    void followKeys (const juce::MidiBuffer&);             // audio thread: what is held once this block's notes are in
    void addHeldKeys (juce::MidiBuffer&) const;            // audio thread: note-ons for every key that was held before this block
    juce::AbstractFifo keyQueue { kKeyQueue };
    KeyEvent keyEvents[kKeyQueue];
    std::atomic<bool> keyQueueOverflowed { false };
    std::atomic<juce::Thread::ThreadID> hostMidiReader { {} };   // the thread that is reading the host's notes into keyboardState right now
    juce::uint16 keysHeld[128] {}, keysHeldBefore[128] {};       // per note, the channels holding it (audio thread)
    juce::uint8 keyVelocity[128] {};
    std::array<std::atomic<juce::uint16>, 128> keysShown {};
    bool arpWasOn = false;
    bool fxRan[kNumFx] {};                                 // which effects ran in the last block: one coming back after being skipped starts empty
    std::unique_ptr<ModelDownloader> downloader;
    int lastDownloadPercent = -1;
    LabState labState;
    juce::File currentFolder;
    juce::String patchName { "Init" };
    juce::String patchCategory, patchOrigin, patchFile;    // of the loaded patch, for the Now Playing card
    juce::StringArray patchTags;
    std::atomic<int> explainToken { 0 };
    std::atomic<int> tweakToken { 0 };
    void applyTweak (const std::vector<TweakChange>&, const juce::String& summary);
    bool tuning = false;
    TasteProfile taste;
    juce::int64 tasteSignature = -1;                       // the ratings folder as last read (sizes and dates), to notice another copy's ratings
    static juce::int64 ratingsSignature();
    void refreshTaste();
    Rating lastRatingMade;
    int ratedThisSession = 0;
    juce::var ratingLine (const Patch&, int verdict, const juce::String& key = {}) const;
    static juce::String ratingKey (const Patch&);         // a hash of the settings alone
    juce::String loadedKey;                                // the key of the sound as it was loaded, so a rating meets its "seen" line
    void appendRatingLine (const juce::var&) const;
    bool patchFavourite = false;
    Patch loadedSnapshot;                                  // values as loaded, to spot edits
    std::vector<Patch> undoStack, redoStack;
    bool applyingUndo = false;
    bool morphInProgress = false;                          // a block drag is running: one undo step for the whole gesture
    void writeFavouriteFlag (const juce::File&, bool);
    std::atomic<int> generationToken { 0 };                // bumps per request; stale callbacks are ignored (read from pool threads)
    std::atomic<bool> cancelRequested { false };
    juce::ThreadPool pool { 2 };                           // last on purpose: destroyed first, so its jobs finish while everything they touch still exists

    JUCE_DECLARE_WEAK_REFERENCEABLE (StacksAudioProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StacksAudioProcessor)
};

} // namespace stacks
