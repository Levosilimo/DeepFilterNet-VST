#include "PluginProcessor.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>

#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace {

juce::String moduleDirectory() {
#if JUCE_WINDOWS
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&moduleDirectory), &module)) {
        wchar_t buffer[MAX_PATH * 4];
        const DWORD length = GetModuleFileNameW(module, buffer, static_cast<DWORD>(std::size(buffer)));
        if (length > 0 && length < std::size(buffer)) {
            return juce::File(juce::String(juce::CharPointer_UTF16(buffer)))
                .getParentDirectory()
                .getFullPathName()
                .replaceCharacter(L'\\', L'/');
        }
    }
#endif
    return juce::File::getSpecialLocation(juce::File::currentApplicationFile).getParentDirectory().getFullPathName();
}

juce::String envString(const char* name) {
#if JUCE_WINDOWS
    wchar_t buffer[4096];
    const DWORD length = GetEnvironmentVariableW(juce::String(name).toWideCharPointer(), buffer, static_cast<DWORD>(std::size(buffer)));
    if (length > 0 && length < std::size(buffer)) return juce::String(juce::CharPointer_UTF16(buffer));
    return {};
#else
    const char* value = std::getenv(name);
    return value ? juce::String(value) : juce::String();
#endif
}

std::string toStdString(const juce::String& value) {
    return value.toStdString();
}

} // namespace

VoxLockVstAudioProcessor::VoxLockVstAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    resolveDefaultPaths();
}

VoxLockVstAudioProcessor::~VoxLockVstAudioProcessor() {
    realtime_.shutdown();
}

void VoxLockVstAudioProcessor::resolveDefaultPaths() {
    const juce::File moduleDir(moduleDirectory());
    const juce::File defaultModels = moduleDir.getChildFile("Models");
    const juce::File defaultEnroll = moduleDir.getChildFile("enrollment_16k.wav");

    const juce::String envModels = envString("VOXLOCK_MODELS_DIR");
    const juce::String envEnroll = envString("VOXLOCK_ENROLL_WAV");
    if (modelDir_.empty()) modelDir_ = envModels.isNotEmpty() ? toStdString(juce::File(envModels).getFullPathName())
                                                               : toStdString(defaultModels.getFullPathName());
    if (enrollmentPath_.empty()) enrollmentPath_ = envEnroll.isNotEmpty() ? toStdString(juce::File(envEnroll).getFullPathName())
                                                                           : toStdString(defaultEnroll.getFullPathName());
}

void VoxLockVstAudioProcessor::prepareFromPaths(double sampleRate) {
    realtime_.shutdown();
    prepared_ = false;
    engineReady_.store(false);
    if (std::abs(sampleRate - dfvst::VoxLockRealtime::kHostSampleRate) > 1.0) {
        setLatencySamples(0);
        return;
    }
    if (!realtime_.prepare(modelDir_, enrollmentPath_)) return;
    prepared_ = true;
    engineReady_.store(realtime_.ready());
    setLatencySamples(engineReady_.load() ? static_cast<int>(dfvst::VoxLockRealtime::kLatencySamples) : 0);
}

void VoxLockVstAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    juce::ignoreUnused(samplesPerBlock);
    sampleRate_ = sampleRate;
    resolveDefaultPaths();
    prepareFromPaths(sampleRate);
}

void VoxLockVstAudioProcessor::releaseResources() {
    realtime_.shutdown();
    prepared_ = false;
    engineReady_.store(false);
}

bool VoxLockVstAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();
    if (input != output) return false;
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

void VoxLockVstAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0) return;

    for (int channel = getTotalNumInputChannels(); channel < getTotalNumOutputChannels(); ++channel) {
        buffer.clear(channel, 0, numSamples);
    }

    if (!engineReady_.load(std::memory_order_acquire)) return;

    const float* inputs[2] = {};
    float* outputs[2] = {};
    for (int channel = 0; channel < numChannels && channel < 2; ++channel) {
        inputs[channel] = buffer.getReadPointer(channel);
        outputs[channel] = buffer.getWritePointer(channel);
    }
    realtime_.processBlock(inputs, outputs, numSamples, numChannels);

    for (int channel = 0; channel < numChannels; ++channel) {
        auto* data = buffer.getWritePointer(channel);
        for (int i = 0; i < numSamples; ++i) {
            if (std::isnan(data[i]) || std::isinf(data[i])) data[i] = 0.0f;
        }
    }
}

juce::AudioProcessorEditor* VoxLockVstAudioProcessor::createEditor() {
    return nullptr;
}

bool VoxLockVstAudioProcessor::hasEditor() const {
    return false;
}

const juce::String VoxLockVstAudioProcessor::getName() const {
    return "VoxLock";
}

bool VoxLockVstAudioProcessor::acceptsMidi() const {
    return false;
}

bool VoxLockVstAudioProcessor::producesMidi() const {
    return false;
}

bool VoxLockVstAudioProcessor::isMidiEffect() const {
    return false;
}

double VoxLockVstAudioProcessor::getTailLengthSeconds() const {
    return static_cast<double>(dfvst::VoxLockRealtime::kLatencySamples) / dfvst::VoxLockRealtime::kHostSampleRate;
}

int VoxLockVstAudioProcessor::getNumPrograms() {
    return 1;
}

int VoxLockVstAudioProcessor::getCurrentProgram() {
    return 0;
}

void VoxLockVstAudioProcessor::setCurrentProgram(int index) {
    juce::ignoreUnused(index);
}

const juce::String VoxLockVstAudioProcessor::getProgramName(int index) {
    juce::ignoreUnused(index);
    return {};
}

void VoxLockVstAudioProcessor::changeProgramName(int index, const juce::String& newName) {
    juce::ignoreUnused(index, newName);
}

void VoxLockVstAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    juce::XmlElement root("VOXLOCK");
    root.setAttribute("modelDir", juce::String(modelDir_.c_str()));
    root.setAttribute("enrollmentWav", juce::String(enrollmentPath_.c_str()));
    copyXmlToBinary(root, destData);
}

void VoxLockVstAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    const std::unique_ptr<juce::XmlElement> root(getXmlFromBinary(data, sizeInBytes));
    if (!root || !root->hasTagName("VOXLOCK")) return;
    const juce::String models = root->getStringAttribute("modelDir");
    const juce::String enroll = root->getStringAttribute("enrollmentWav");
    if (models.isNotEmpty()) modelDir_ = toStdString(models);
    if (enroll.isNotEmpty()) enrollmentPath_ = toStdString(enroll);
}

bool VoxLockVstAudioProcessor::isEngineReady() const {
    return engineReady_.load(std::memory_order_acquire);
}

std::string VoxLockVstAudioProcessor::getLastEngineError() const {
    return realtime_.lastError();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new VoxLockVstAudioProcessor();
}
