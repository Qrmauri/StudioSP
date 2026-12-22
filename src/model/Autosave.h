#pragma once
#include <juce_core/juce_core.h>
#include <vector>
namespace studiosp::model {
inline juce::File appDataFolder() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("StudioSP");
}
// One recovery file per running window. Its lock dies with the process, so a file
// whose lock is free was left behind by a crash. Create and destroy on one thread.
class Autosave {
public:
    explicit Autosave(juce::File directory) : folder(std::move(directory)),
        file(folder.getChildFile(juce::Uuid().toString() + ".studiosp")), lock(lockName(file)) { lock.enter(0); }
    ~Autosave() { lock.exit(); }
    bool write(const juce::MemoryBlock& state) const {
        return folder.createDirectory().wasOk() && file.replaceWithData(state.getData(), state.getSize());
    }
    void discard() const { file.deleteFile(); }
    const juce::File& getFile() const { return file; }
    std::vector<juce::File> findAbandoned() const {
        std::vector<juce::File> result;
        for (const auto& candidate : folder.findChildFiles(juce::File::findFiles, false, "*.studiosp")) {
            if (candidate == file) continue;
            juce::InterProcessLock other(lockName(candidate));
            if (other.enter(0)) { other.exit(); result.push_back(candidate); }
        }
        return result;
    }
private:
    juce::File folder, file;
    juce::InterProcessLock lock;
    static juce::String lockName(const juce::File& target) { return "StudioSP-autosave-" + target.getFileNameWithoutExtension(); }
};
inline std::vector<juce::File> readRecentProjects(const juce::File& settings) {
    std::vector<juce::File> result; const auto json = juce::JSON::parse(settings);
    if (const auto* paths = json.getProperty("projects", {}).getArray())
        for (const auto& path : *paths)
            if (path.isString() && juce::File::isAbsolutePath(path.toString()) && result.size() < 10) result.emplace_back(path.toString());
    return result;
}
inline bool addRecentProject(const juce::File& settings, const juce::File& project) {
    juce::Array<juce::var> paths; paths.add(project.getFullPathName());
    for (const auto& old : readRecentProjects(settings)) if (old != project && paths.size() < 10) paths.add(old.getFullPathName());
    auto object = std::make_unique<juce::DynamicObject>(); object->setProperty("projects", paths);
    return settings.getParentDirectory().createDirectory().wasOk() && settings.replaceWithText(juce::JSON::toString(juce::var(object.release())));
}
}
