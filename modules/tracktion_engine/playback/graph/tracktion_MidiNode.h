/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

/** A Node that plays MIDI data from a MidiMessageSequence,
    at a specific MIDI channel.
*/
class MidiNode final    : public tracktion::graph::Node,
                          public TracktionEngineNode
{
public:
    /** Creates a MidiNode from a set of sequences, calling updateMatchedPairs() on them. */
    MidiNode (std::vector<juce::MidiMessageSequence> sequences,
              MidiList::TimeBase,
              juce::Range<int> midiChannelNumbers,
              bool useMPE,
              juce::Range<double> editSection,
              LiveClipLevel,
              ProcessState&,
              EditItemID,
              std::function<bool()> shouldBeMutedDelegate = nullptr);

    /** Creates a MidiNode that shares an immutable set of sequences, e.g. with other nodes or
        across graph rebuilds, without copying them.
        The sequences must already have had updateMatchedPairs() called on them.
    */
    MidiNode (std::shared_ptr<const std::vector<juce::MidiMessageSequence>> matchedSequences,
              MidiList::TimeBase,
              juce::Range<int> midiChannelNumbers,
              bool useMPE,
              juce::Range<double> editSection,
              LiveClipLevel,
              ProcessState&,
              EditItemID,
              std::function<bool()> shouldBeMutedDelegate = nullptr);

    tracktion::graph::NodeProperties getNodeProperties() override;
    void prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo&) override;
    bool isReadyToProcess() override;
    void process (ProcessContext&) override;

private:
    //==============================================================================
    std::shared_ptr<const std::vector<juce::MidiMessageSequence>> ms;
    const MidiList::TimeBase timeBase;
    int64_t lastStart = 0;
    size_t currentSequence = 0;
    juce::Range<int> channelNumbers;
    bool useMPEChannelMode;
    juce::Range<double> editRange;
    LiveClipLevel clipLevel;
    EditItemID editItemID;
    std::function<bool()> shouldBeMutedDelegate = nullptr;

    double sampleRate = 44100.0;
    int currentIndex = 0;
    MPESourceID midiSourceID = createUniqueMPESourceID();
    bool wasMute = false, shouldCreateMessagesForTime = false;
    std::optional<double> lastSectionEnd;   // Where the last section in the clip ended, so its start isn't played twice

    juce::Array<juce::MidiMessage> controllerMessagesScratchBuffer;

    //==============================================================================
    void processSection (Node::ProcessContext&,
                         juce::Range<double> sectionEditTime,
                         double secondsPerTimeBase,
                         const juce::MidiMessageSequence&);
};

} // namespace tracktion::inline engine
