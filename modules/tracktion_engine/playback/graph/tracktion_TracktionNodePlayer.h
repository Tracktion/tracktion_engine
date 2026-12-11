/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#pragma once


namespace tracktion::inline engine {

//==============================================================================
//==============================================================================
/**
    Plays back a Node with PlayHeadState and ProcessState.
*/
class TracktionNodePlayer
{
public:
    /** The fewest samples a block is split in to where the tempo changes in it. */
    static constexpr int minSectionNumSamples = 64;

    /** Creates an NodePlayer to process a Node. */
    TracktionNodePlayer (ProcessState& processStateToUse)
        : playHeadState (processStateToUse.playHeadState),
          processState (processStateToUse)
    {
    }

    /** Creates an NodePlayer to process a Node. */
    TracktionNodePlayer (ProcessState& processStateToUse,
                         tracktion::graph::LockFreeMultiThreadedNodePlayer::ThreadPoolCreator poolCreator,
                         juce::AudioWorkgroup audioWorkgroup = {})
        : playHeadState (processStateToUse.playHeadState),
          processState (processStateToUse),
          nodePlayer (std::move (poolCreator), std::move (audioWorkgroup))
    {
    }

    /** Creates an NodePlayer to process a Node. */
    TracktionNodePlayer (std::unique_ptr<tracktion::graph::Node> node,
                         ProcessState& processStateToUse,
                         double sampleRate, int blockSize,
                         tracktion::graph::LockFreeMultiThreadedNodePlayer::ThreadPoolCreator poolCreator,
                         juce::AudioWorkgroup audioWorkgroup = {})
        : TracktionNodePlayer (processStateToUse, std::move (poolCreator), std::move (audioWorkgroup))
    {
        nodePlayer.setNode (std::move (node), sampleRate, blockSize);
    }

    /** Sets the number of threads to use for rendering.
        This can be 0 in which case only the process calling thread will be used for processing.
        N.B. this will pause processing whilst updating the threads so there will be a gap in the audio.
    */
    void setNumThreads (size_t numThreads)
    {
        nodePlayer.setNumThreads (numThreads);
    }

    tracktion::graph::Node* getNode()
    {
        return nodePlayer.getNode();
    }

    void setNode (std::unique_ptr<tracktion::graph::Node> newNode)
    {
        nodePlayer.setNode (std::move (newNode));
    }

    void setNode (std::unique_ptr<tracktion::graph::Node> newNode, double sampleRateToUse, int blockSizeToUse)
    {
        nodePlayer.setNode (std::move (newNode), sampleRateToUse, blockSizeToUse);
    }

    void prepareToPlay (double sampleRateToUse, int blockSizeToUse)
    {
        nodePlayer.prepareToPlay (sampleRateToUse, blockSizeToUse);
    }

    /** Processes a block of audio and MIDI data.
        Returns the number of times a node was checked but unable to be processed.
    */
    int process (const tracktion::graph::Node::ProcessContext& pc)
    {
        int numMisses = 0;
        playHeadState.playHead.setReferenceSampleRange (pc.referenceSampleRange);

        // Check to see if the timeline needs to be processed in two halves due to looping
        const auto splitTimelineRange = referenceSampleRangeToSplitTimelineRange (playHeadState.playHead, pc.referenceSampleRange);

        if (splitTimelineRange.isSplit)
        {
            const auto firstRangeLength = splitTimelineRange.timelineRange1.getLength();

            numMisses += processReferenceRange (pc, pc.referenceSampleRange.withLength (firstRangeLength));
            numMisses += processReferenceRange (pc, pc.referenceSampleRange.withStart (pc.referenceSampleRange.getStart() + firstRangeLength));
        }
        else
        {
            numMisses += processReferenceRange (pc, pc.referenceSampleRange);
        }

        return numMisses;
    }

    /** Clears the Node currently playing. */
    void clearNode()
    {
        nodePlayer.clearNode();
    }

    /** Destroys the previous graph once the audio thread has moved on from it.
        Returns true if nothing is left to free, false if it should be called again later.
        @see LockFreeMultiThreadedNodePlayer::freeRetiredGraph
    */
    bool freeRetiredGraph()
    {
        return nodePlayer.freeRetiredGraph();
    }

    /** Returns the current sample rate. */
    double getSampleRate() const
    {
        return nodePlayer.getSampleRate();
    }

    /** @internal */
    void enablePooledMemoryAllocations (bool enablePooledMemory)
    {
        nodePlayer.enablePooledMemoryAllocations (enablePooledMemory);
    }

    /* @internal. */
    void enableNodeMemorySharing (bool enableNodeMemorySharing)
    {
        nodePlayer.enableNodeMemorySharing (enableNodeMemorySharing);
    }

    /// Enables or disables latency compensation - it is enabled by default.
    void setLatencyCompensationEnabled (bool shouldEnable)
    {
        nodePlayer.setLatencyCompensationEnabled (shouldEnable);
    }

private:
    tracktion::graph::PlayHeadState& playHeadState;
    ProcessState& processState;
    MidiMessageArray scratchMidi;
    const tempo::Sequence* tempoChangeSequence = nullptr;
    std::optional<tempo::Sequence::Position> tempoChangePosition;   // Finds the tempo changes in each block
    tracktion::graph::LockFreeMultiThreadedNodePlayer nodePlayer;

    tracktion::graph::Node::ProcessContext getSubProcessContext (const tracktion::graph::Node::ProcessContext& pc, juce::Range<int64_t> subReferenceSampleRange)
    {
        jassert (! pc.referenceSampleRange.isEmpty());
        jassert (pc.referenceSampleRange.contains (subReferenceSampleRange));

        const auto originalReferenceLength = (double) pc.referenceSampleRange.getLength();
        const juce::Range<double> proportion ((double (subReferenceSampleRange.getStart() - pc.referenceSampleRange.getStart())) / originalReferenceLength,
                                              (double (subReferenceSampleRange.getEnd() - pc.referenceSampleRange.getStart())) / originalReferenceLength);

        const auto startSample  = (choc::buffer::FrameCount) std::llround (proportion.getStart() * pc.numSamples);
        const auto endSample    = (choc::buffer::FrameCount) std::llround (proportion.getEnd() * pc.numSamples);
        const choc::buffer::FrameRange sampleRange { startSample, endSample };

        auto destAudio = pc.buffers.audio.getFrameRange (sampleRange);

        return { sampleRange.size(), subReferenceSampleRange, { destAudio, pc.buffers.midi } };
    }

    int processReferenceRange (const tracktion::graph::Node::ProcessContext& pc, juce::Range<int64_t> referenceSampleRange)
    {
        return processTempoChanges (getSubProcessContext (pc, referenceSampleRange));
    }

    int processTempoChanges (const tracktion::graph::Node::ProcessContext& pc)
    {
        int numMisses = 0;
        playHeadState.playHead.setReferenceSampleRange (pc.referenceSampleRange);

        const auto sampleRate = nodePlayer.getSampleRate();
        processState.update (sampleRate, pc.referenceSampleRange, ProcessState::UpdateContinuityFlags::no);
        const auto timeRange = processState.editTimeRange;

        if (auto tempoSequence = processState.getTempoSequence())
        {
            if (tempoSequence != tempoChangeSequence)
            {
                tempoChangeSequence = tempoSequence;
                tempoChangePosition.emplace (*tempoSequence);
            }

            // Split the block at each change in it, so each section has a single tempo
            auto& position = *tempoChangePosition;
            position.set (timeRange.getStart());
            double startProportion = 0.0;

            for (;;)
            {
                const auto nextTempoChangePosition = position.getTimeOfNextChange();

                if (nextTempoChangePosition <= position.getTime()
                    || ! timeRange.contains (nextTempoChangePosition))
                    break;

                position.set (nextTempoChangePosition);
                const double proportion = (nextTempoChangePosition - timeRange.getStart()) / timeRange.getLength();
                const auto numSamples = std::llround (pc.numSamples * (proportion - startProportion));
                const auto numSamplesLeft = std::llround (pc.numSamples * (1.0 - proportion));

                // Sections are kept to a minimum size as not all plugins cope with tiny blocks, so close
                // changes share one. That has its events placed as if it had the average of its tempos,
                // which puts them out by less than the minimum size, and doesn't build up as every
                // section still starts and ends on the right beats
                if (numSamples < minSectionNumSamples || numSamplesLeft < minSectionNumSamples)
                    continue;

                processSubRange (pc, { startProportion, proportion });
                startProportion = proportion;
            }

            // Process any remaining buffer proportion
            if (startProportion < 1.0)
                processSubRange (pc, { startProportion, 1.0 });
        }
        else
        {
            processSubRange (pc, { 0.0, 1.0 });
        }

        return numMisses;
    }

    int processSubRange (const tracktion::graph::Node::ProcessContext& pc, juce::Range<double> proportion)
    {
        assert (pc.numSamples > 0);
        assert (proportion.getStart() >= 0.0);
        assert (proportion.getEnd() <= 1.0);
        const auto sampleRate = nodePlayer.getSampleRate();

        const auto startReferenceSample = pc.referenceSampleRange.getStart() + (int64_t) std::llround (proportion.getStart() * double (pc.referenceSampleRange.getLength()));
        const auto endReferenceSample   = pc.referenceSampleRange.getStart() + (int64_t) std::llround (proportion.getEnd()   * double (pc.referenceSampleRange.getLength()));
        const juce::Range<int64_t> referenceRange (startReferenceSample, endReferenceSample);

        const auto startSample  = (choc::buffer::FrameCount) std::llround (proportion.getStart() * pc.numSamples);
        const auto endSample    = (choc::buffer::FrameCount) std::llround (proportion.getEnd() * pc.numSamples);
        const choc::buffer::FrameRange sampleRange { startSample, endSample };

        if (sampleRange.size() == 0)
            return 0;

        auto destAudio = pc.buffers.audio.getFrameRange (sampleRange);
        scratchMidi.clear();

        tracktion::graph::Node::ProcessContext pc2 { sampleRange.size(), referenceRange, { destAudio, scratchMidi } };
        processState.update (sampleRate, referenceRange, ProcessState::UpdateContinuityFlags::yes);
        const auto numMisses = nodePlayer.process (pc2);

        // Merge back MIDI from end of block
        const auto offset = TimeDuration::fromSamples (startReferenceSample - pc.referenceSampleRange.getStart(), sampleRate);
        pc.buffers.midi.mergeFromWithOffset (scratchMidi, offset.inSeconds());

        return numMisses;
    }
};

} // namespace tracktion::inline engine
