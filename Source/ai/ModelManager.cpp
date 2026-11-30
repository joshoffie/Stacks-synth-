#include "ModelManager.h"
#include "../Product.h"

namespace stacks
{

juce::File ModelManager::appDataDirectory()
{
    return product::appDataDirectory();
}

juce::File ModelManager::modelsDirectory()
{
    return appDataDirectory().getChildFile ("models");
}

// The installer puts the engine data where every account can read it; a copy
// the user downloaded themselves (or dropped in) wins.
juce::File ModelManager::sharedModelsDirectory()
{
    return product::sharedDataDirectory().getChildFile ("models");
}

juce::File ModelManager::locateModelFile (const juce::String& fileName)
{
    const auto mine = modelsDirectory().getChildFile (fileName);
    if (mine.existsAsFile()) return mine;
    const auto shared = sharedModelsDirectory().getChildFile (fileName);
    if (shared.existsAsFile()) return shared;
    const auto former = product::formerSharedDataDirectory().getChildFile ("models").getChildFile (fileName);   // put there by an installer of the former name
    if (former.existsAsFile()) return former;
    return mine;   // where a download would land
}

std::vector<ModelInfo> ModelManager::builtInCatalogue()
{
    std::vector<ModelInfo> list;

    auto add = [&] (const char* id, const char* label, const char* note, const char* url, juce::int64 bytes, const char* fileName)
    {
        ModelInfo m;
        m.id = id; m.label = label; m.note = note; m.url = url; m.bytes = bytes;
        m.file = locateModelFile (fileName);
        list.push_back (m);
    };

    // Official Qwen GGUF builds. Sizes are for the progress bar only.
    add ("qwen3-1.7b", "Qwen3 1.7B", "fastest, simpler ideas, 1.8 GB download",
         "https://huggingface.co/Qwen/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q8_0.gguf", 1834426016LL, "Qwen3-1.7B-Q8_0.gguf");
    add ("qwen3-4b", "Qwen3 4B", "recommended, 2.5 GB download",
         "https://huggingface.co/Qwen/Qwen3-4B-GGUF/resolve/main/Qwen3-4B-Q4_K_M.gguf", 2497280256LL, "Qwen3-4B-Q4_K_M.gguf");
    add ("qwen3-8b", "Qwen3 8B", "richest, about half the speed of 4B, 5.0 GB download",
         "https://huggingface.co/Qwen/Qwen3-8B-GGUF/resolve/main/Qwen3-8B-Q4_K_M.gguf", 5027782944LL, "Qwen3-8B-Q4_K_M.gguf");

    return list;
}

// Ollama stores models as plain GGUF blobs; its manifests tell us which blob
// is which. Reusing them means no second download for Ollama users.
std::vector<ModelInfo> ModelManager::ollamaCopies()
{
    std::vector<ModelInfo> list;
    const auto root = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".ollama/models");
    const auto library = root.getChildFile ("manifests/registry.ollama.ai/library");
    if (! library.isDirectory())
        return list;

    for (const auto& modelDir : library.findChildFiles (juce::File::findDirectories, false))
    {
        for (const auto& manifest : modelDir.findChildFiles (juce::File::findFiles, false))
        {
            auto parsed = juce::JSON::parse (manifest.loadFileAsString());
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr) continue;
            auto* layers = obj->getProperty ("layers").getArray();
            if (layers == nullptr) continue;

            for (const auto& layer : *layers)
            {
                auto* lo = layer.getDynamicObject();
                if (lo == nullptr || ! lo->getProperty ("mediaType").toString().endsWith ("image.model"))
                    continue;

                const auto blob = root.getChildFile ("blobs").getChildFile (lo->getProperty ("digest").toString().replaceCharacter (':', '-'));
                if (! blob.existsAsFile())
                    continue;

                const auto name = modelDir.getFileName();
                const auto tag  = manifest.getFileName();
                ModelInfo m;
                m.id = "ollama:" + name + ":" + tag;
                m.label = name.substring (0, 1).toUpperCase() + name.substring (1) + " " + tag.toUpperCase();
                m.note = "already on this Mac (Ollama's copy), no download";
                m.file = blob;
                m.bytes = blob.getSize();
                m.installed = true;
                m.fromOllama = true;
                list.push_back (m);
            }
        }
    }

    std::sort (list.begin(), list.end(), [] (const ModelInfo& a, const ModelInfo& b) { return a.label < b.label; });
    return list;
}

std::vector<ModelInfo> ModelManager::catalogue()
{
    auto list = builtInCatalogue();
    for (auto& m : list)
        m.installed = m.file.existsAsFile() && m.file.getSize() > 1024 * 1024;

    for (auto& m : ollamaCopies())
        list.push_back (m);
    for (auto& m : customModels())
        list.push_back (m);
    return list;
}

juce::File ModelManager::customModelsFile() { return appDataDirectory().getChildFile ("custom-models.json"); }

std::vector<ModelInfo> ModelManager::customModels()
{
    std::vector<ModelInfo> list;
    if (auto* arr = juce::JSON::parse (customModelsFile().loadFileAsString()).getArray())
        for (const auto& v : *arr)
        {
            juce::File f (product::adoptPath (v.toString()));   // written down while the data folder had its former name
            ModelInfo m;
            m.id = "file:" + f.getFullPathName();
            m.label = f.getFileNameWithoutExtension().substring (0, 36);
            m.note = "your own model, loaded from " + f.getParentDirectory().getFullPathName();
            m.file = f;
            m.bytes = f.existsAsFile() ? f.getSize() : 0;
            m.installed = f.existsAsFile() && m.bytes > 1024 * 1024;
            list.push_back (m);
        }
    return list;
}

juce::String ModelManager::addCustomModel (const juce::File& f)
{
    juce::Array<juce::var> arr;
    if (auto* existing = juce::JSON::parse (customModelsFile().loadFileAsString()).getArray())
        arr = *existing;
    if (! arr.contains (juce::var (f.getFullPathName())))
        arr.add (f.getFullPathName());
    appDataDirectory().createDirectory();
    customModelsFile().replaceWithText (juce::JSON::toString (juce::var (arr)));
    return "file:" + f.getFullPathName();
}

void ModelManager::removeCustomModel (const juce::String& id)
{
    juce::Array<juce::var> arr, kept;
    if (auto* existing = juce::JSON::parse (customModelsFile().loadFileAsString()).getArray())
        arr = *existing;
    for (const auto& v : arr)
        if ("file:" + v.toString() != id)
            kept.add (v);
    customModelsFile().replaceWithText (juce::JSON::toString (juce::var (kept)));
}

std::optional<ModelInfo> ModelManager::find (const juce::String& id)
{
    for (const auto& m : catalogue())
        if (m.id == id)
            return m;
    return std::nullopt;
}

//==============================================================================
ModelDownloader::ModelDownloader() : alive (std::make_shared<bool> (true)) {}

ModelDownloader::~ModelDownloader()
{
    *alive = false;
    cancel();
}

bool ModelDownloader::start (const ModelInfo& m, juce::String& error)
{
    if (task != nullptr)
    {
        error = "a download is already running";
        return false;
    }
    if (m.url.isEmpty())
    {
        error = "this model has no download source";
        return false;
    }

    info = m;
    info.file.getParentDirectory().createDirectory();

    // Each download writes to a file of its own. Two copies fetching one model used to share one
    // ".part": the second deleted the first's, and the first to finish moved the other's half-written
    // file into place as the model. What a crashed download left behind is cleared here instead: a
    // transfer that is still running touches its file all the time, so only idle ones go.
    const auto stem = info.file.getFileName();
    for (const auto& old : info.file.getParentDirectory().findChildFiles (juce::File::findFiles, false, stem + "*.part"))
        if ((juce::Time::getCurrentTime() - old.getLastModificationTime()).inMinutes() > 15.0)
            old.deleteFile();
    partFile = info.file.getSiblingFile (stem + "." + juce::String::toHexString (juce::Random::getSystemRandom().nextInt()) + ".part");
    partFile.deleteFile();
    expectedBytes = 0;

    task = juce::URL (info.url).downloadToFile (partFile, juce::URL::DownloadTaskOptions().withListener (this));
    if (task == nullptr)
    {
        error = "could not start the download";
        return false;
    }
    return true;
}

void ModelDownloader::cancel()
{
    if (task == nullptr)
        return;
    task.reset();          // stops the transfer
    partFile.deleteFile();
}

void ModelDownloader::progress (juce::URL::DownloadTask*, juce::int64 bytesDownloaded, juce::int64 totalLength)
{
    const auto total = totalLength > 0 ? totalLength : info.bytes;
    if (totalLength > 0)
        expectedBytes = totalLength;   // what the server says the file is; the catalogue's sizes are only for the progress bar
    std::weak_ptr<bool> weak = alive;
    juce::MessageManager::callAsync ([this, weak, bytesDownloaded, total]
    {
        if (auto a = weak.lock(); a && *a && onProgress)
            onProgress (bytesDownloaded, total);
    });
}

void ModelDownloader::finished (juce::URL::DownloadTask*, bool success)
{
    std::weak_ptr<bool> weak = alive;
    juce::MessageManager::callAsync ([this, weak, success]
    {
        auto a = weak.lock();
        if (! a || ! *a)
            return;

        juce::String error;
        bool ok = success;
        const auto got = partFile.getSize();
        const auto expected = expectedBytes.load();
        if (ok && got < 1024 * 1024)
        {
            ok = false;
            error = "the download was empty";
        }
        else if (ok && expected > 0 && got != expected)
        {
            ok = false;
            error = "the download stopped early";
        }
        if (ok)
        {
            if (info.file.existsAsFile() && info.file.getSize() == got)
                partFile.deleteFile();   // another open copy finished the same download first: that file stays
            else
            {
                info.file.deleteFile();
                ok = partFile.moveFileTo (info.file);
                if (! ok) error = "could not move the file into place";
            }
        }
        else
        {
            if (error.isEmpty()) error = "download failed (check your connection)";
            partFile.deleteFile();
        }

        task.reset();
        if (onFinished)
            onFinished (ok, error);
    });
}

} // namespace stacks
