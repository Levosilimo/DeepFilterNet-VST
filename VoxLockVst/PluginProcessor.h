#pragma once

#include "VoxLockRealtime.h"

#include <JuceHeader.h>
#include <atomic>
#include <memory>
#include <string>

class VoxLockVstAudioProcessor final : public juce::AudioProcessor
{
public:
    VoxLockVstAudioProcessor();
    ~VoxLockVstAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    bool isEngineReady() const;
    std::string getLastEngineError() const;

private:
    void prepareFromPaths(double sampleRate);
    void resolveDefaultPaths();

    dfvst::VoxLockRealtime realtime_;
    std::string modelDir_;
    std::string enrollmentPath_;
    double sampleRate_ = 0.0;
    bool prepared_ = false;
    std::atomic<bool> engineReady_ { false };
};
