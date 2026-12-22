/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#ifndef REPLACE_ELASTIQUE_WITH_DIRECT_MODE
 #define REPLACE_ELASTIQUE_WITH_DIRECT_MODE 1
#endif

namespace tracktion::inline engine {

//==============================================================================
//==============================================================================
namespace utils
{
    inline void zeroSamplesOutsideClipRange (choc::buffer::ChannelArrayView<float> buffer,
                                             BeatRange editBeatRange,
                                             BeatRange clipBeatRange)
    {
        if (editBeatRange.isEmpty())
            return;

        using choc::buffer::FrameCount;
        const auto beatsToClearAtStart  = clipBeatRange.getStart() - editBeatRange.getStart();
        const auto beatsToClearAtEnd    = editBeatRange.getEnd() - clipBeatRange.getEnd();

        const auto editBeatRangeLength = editBeatRange.getLength();
        const auto numFrames = buffer.getNumFrames();

        if (beatsToClearAtStart > 0_bd)
        {
            const auto numSamplesToClearAtStart = std::min (numFrames,
                                                            static_cast<FrameCount> (numFrames * (beatsToClearAtStart / editBeatRangeLength) + 0.5));

            if (numSamplesToClearAtStart > 0)
                buffer.getStart (numSamplesToClearAtStart).clear();
        }

        if (beatsToClearAtEnd > 0_bd)
        {
            const auto numSamplesToClearAtEnd = std::min (numFrames,
                                                          static_cast<FrameCount> (numFrames * (beatsToClearAtEnd / editBeatRangeLength) + 0.5));

          if (numSamplesToClearAtEnd)
              buffer.getEnd (numSamplesToClearAtEnd).clear();
        }
    }

    inline TimeStretcher::Mode replaceElastiqueWithDirectMode (TimeStretcher::Mode m)
    {
       #if REPLACE_ELASTIQUE_WITH_DIRECT_MODE
        if (m == TimeStretcher::elastiquePro)           return TimeStretcher::elastiqueDirectPro;
        if (m == TimeStretcher::elastiqueEfficient)     return TimeStretcher::elastiqueDirectEfficient;
        if (m == TimeStretcher::elastiqueMobile)        return TimeStretcher::elastiqueDirectMobile;
       #endif

        return m;
    }

    inline TimeStretcher::Mode replaceElastiqueWithDirectModeIfNotRendering (TimeStretcher::Mode m, bool isRendering)
    {
        return isRendering ? m: replaceElastiqueWithDirectMode (m);
    }
}

//==============================================================================
//==============================================================================
class AudioFileCacheReader final    : public AudioReader
{
public:
    AudioFileCacheReader (AudioFileCache::Reader::Ptr ptr, TimeDuration timeout,
                          const ChannelConfiguration& destChannels,
                          const ChannelConfiguration& sourceChannels)
        : reader (std::move (ptr)), timeoutMs ((int) std::lround (timeout.inSeconds() * 1000.0)),
          destChannelConfig (destChannels), sourceChannelConfig (sourceChannels)
    {
    }

    choc::buffer::ChannelCount getNumChannels() override
    {
        return numChannels;
    }

    SampleCount getPosition() override
    {
        return position;
    }

    void setPosition (SampleCount t) override
    {
        // When looping, the reader wraps this in to the loop but the position returned carries on
        // from it, so readers above don't see it jump back at each loop end
        position = t;
        reader->setReadPosition (t);
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, getSampleRate()));
    }

    void setLoopRange (TimeRange loopRange)
    {
        reader->setLoopRange (toSamples (loopRange, getSampleRate()));
    }

    void reset() override
    {}

    double getSampleRate() override
    {
        return reader->getSampleRate();
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        position += (SampleCount) destBuffer.getNumFrames();

        auto buffer = toAudioBuffer (destBuffer);
        return reader->readSamples ((int) destBuffer.getNumFrames(),
                                    buffer,
                                    destChannelConfig,
                                    0,
                                    sourceChannelConfig,
                                    timeoutMs);
    }

    AudioFileCache::Reader::Ptr reader;
    SampleCount position = 0;
    int timeoutMs;
    const ChannelConfiguration destChannelConfig;
    const ChannelConfiguration sourceChannelConfig;
    const choc::buffer::ChannelCount numChannels { static_cast<choc::buffer::ChannelCount> (destChannelConfig.size()) };
};

//==============================================================================
class SingleInputAudioReader : public AudioReader
{
public:
    SingleInputAudioReader (std::unique_ptr<AudioReader> input)
        : source (std::move (input))
    {
    }

    choc::buffer::ChannelCount getNumChannels() override    { return source->getNumChannels(); }
    SampleCount getPosition() override                      { return source->getPosition(); }
    void setPosition (SampleCount t) override               { source->setPosition (t); }
    void setPosition (TimePosition t) override              { source->setPosition (t); }
    void reset() override                                   { source->reset(); }
    double getSampleRate() override                         { return source->getSampleRate(); }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        return source->readSamples (destBuffer);
    }

    std::unique_ptr<AudioReader> source;
};

//==============================================================================
class ResamplerReader : public SingleInputAudioReader
{
public:
    ResamplerReader (std::unique_ptr<AudioReader> input)
        : SingleInputAudioReader (std::move (input))
    {
    }

    /** Sets a ratio to increase or decrease playback speed. */
    virtual void setSpeedRatio (double newSpeedRatio) = 0;

    /** Sets a l/r gain to apply to channels. */
    virtual void setGains (float leftGain, float rightGain) = 0;
};


class LagrangeResamplerReader final : public ResamplerReader
{
public:
    LagrangeResamplerReader (std::unique_ptr<AudioReader> input, double sampleRateToConvertTo)
        : ResamplerReader (std::move (input)), destSampleRate (sampleRateToConvertTo)
    {
        for (int i = (int) source->getNumChannels(); --i >= 0;)
        {
            resamplers.emplace_back();
            resamplers.back().reset();
        }
    }

    void reset() override
    {
        for (auto& r : resamplers)
            r.reset();

        subSamplePos = 1.0;
        hasBeenReset = true;
    }

    SampleCount getPosition() override
    {
        return getReadPosition();
    }

    void setPosition (SampleCount t) override
    {
        // Carry on from where the last block ended rather than re-seeking the source to a rounded
        // position, which would skip or repeat a sample under the interpolators
        if (! hasBeenReset && std::abs (t - getReadPosition()) <= 1)
            return;

        // The position has jumped, so reset to stop the interpolators blending in samples from the old position
        readPosition = (double) t;
        reset();
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, destSampleRate));
    }

    /** Sets a ratio to increase or decrease playback speed. */
    void setSpeedRatio (double newSpeedRatio) override
    {
        assert (newSpeedRatio > 0);
        speedRatio = newSpeedRatio;
    }

    /** Sets a l/r gain to apply to channels. */
    void setGains (float leftGain, float rightGain) override
    {
        gains[0] = leftGain;
        gains[1] = rightGain;
    }

    double getSampleRate() override
    {
        return destSampleRate;
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        const auto numChannels = destBuffer.getNumChannels();
        assert (numChannels <= (choc::buffer::ChannelCount) resamplers.size());
        bool ok = true;

        if (std::exchange (hasBeenReset, false))
        {
            // Start the source at the read position and give the interpolators their latency's worth of it
            // at unity speed, so the first frame they produce lines up with the read position
            source->setPosition (TimePosition::fromSamples (getReadPosition(), destSampleRate));

            constexpr auto latencyNumFrames = static_cast<int> (juce::LagrangeInterpolator::getBaseLatency());
            AudioScratchBuffer latencyScratch ((int) numChannels, latencyNumFrames);
            auto latencyView = toBufferView (latencyScratch.buffer);
            latencyView.clear();
            ok = readResampling (latencyView, 1.0);
        }

        readPosition += destBuffer.getNumFrames() * speedRatio;

        return readResampling (destBuffer, sampleRatio * speedRatio) && ok;
    }

    const double destSampleRate;
    const double sourceSampleRate { source->getSampleRate() };
    const double sampleRatio { sourceSampleRate / destSampleRate  };
    double speedRatio = 1.0, readPosition = 0.0, subSamplePos = 1.0;
    std::vector<juce::LagrangeInterpolator> resamplers;
    float gains[2] = { 1.0f, 1.0f };
    bool hasBeenReset = true;

    SampleCount getReadPosition() const
    {
        // Rounds rather than truncates as a block straddling the start of a clip reads from before it
        return static_cast<SampleCount> (std::llround (readPosition));
    }

    /** Steps the interpolators' sub-sample position on by a number of frames, returning how many source
        samples they'll use. This mirrors juce::GenericInterpolator so the source can be read exactly as
        far as they get, rather than skipping or repeating samples between blocks.
    */
    int advanceSubSamplePos (double ratio, choc::buffer::FrameCount numFrames)
    {
        int numSourceFrames = 0;

        for (choc::buffer::FrameCount i = 0; i < numFrames; ++i)
        {
            while (subSamplePos >= 1.0)
            {
                ++numSourceFrames;
                subSamplePos -= 1.0;
            }

            subSamplePos += ratio;
        }

        return numSourceFrames;
    }

    bool readResampling (choc::buffer::ChannelArrayView<float> destBuffer, double ratio)
    {
        const auto numChannels = destBuffer.getNumChannels();
        const auto numDestFrames = destBuffer.getNumFrames();
        const auto numSourceFrames = advanceSubSamplePos (ratio, numDestFrames);

        AudioScratchBuffer fileData ((int) numChannels, numSourceFrames);
        auto fileDataView = toBufferView (fileData.buffer);
        const bool ok = source->readSamples (fileDataView);

        for (choc::buffer::ChannelCount channel = 0; channel < numChannels; ++channel)
        {
            if (channel < (choc::buffer::ChannelCount) resamplers.size())
            {
                const auto src = fileData.buffer.getReadPointer ((int) channel);
                const auto dest = destBuffer.getChannel (channel).data.data;

                [[maybe_unused]] const auto numUsed = resamplers[(size_t) channel].processAdding (ratio, src, dest, (int) numDestFrames, gains[channel & 1]);
                assert (numUsed == numSourceFrames);
            }
            else
            {
                destBuffer.getChannel (channel).clear();
            }
        }

        return ok;
    }
};


class HighQualityResamplerReader final  : public ResamplerReader
{
public:
    HighQualityResamplerReader (std::unique_ptr<AudioReader> input,
                                double sampleRateToConvertTo, ResamplingQuality resamplingQuality)
        : ResamplerReader (std::move (input)),
          numChannels ((int) source->getNumChannels()),
          destSampleRate (sampleRateToConvertTo)
    {
        const int converterType = [&]
            {
                switch (resamplingQuality)
                {
                    case ResamplingQuality::sincFast:   return src::SRC_SINC_FASTEST;
                    case ResamplingQuality::sincMedium: return src::SRC_SINC_MEDIUM_QUALITY;
                    case ResamplingQuality::sincBest:   return src::SRC_SINC_BEST_QUALITY;
                    case ResamplingQuality::lagrange:   [[ fallthrough ]];
                    default: assert (false); return src::SRC_SINC_FASTEST;
                }
            }();

        int error = 0;
        src_state = src::src_callback_new (srcReadCallback,
                                           converterType, numChannels, &error, this);
        assert (error == 0);
    }

    ~HighQualityResamplerReader() override
    {
        src_delete (src_state);
    }

    SampleCount getPosition() override
    {
        return getReadPosition();
    }

    void setPosition (SampleCount t) override
    {
        if (std::abs (t - getReadPosition()) <= 1)
            return;

        readPosition = (double) t;

        source->setPosition (TimePosition::fromSamples (t, destSampleRate));

        src_reset (src_state);
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, destSampleRate));
    }

    double getSampleRate() override
    {
        return destSampleRate;
    }

    /** Sets a ratio to increase or decrease playback speed. */
    void setSpeedRatio (double newSpeedRatio) override
    {
        assert (newSpeedRatio > 0);
        speedRatio = newSpeedRatio;
    }

    /** Sets a l/r gain to apply to channels. */
    void setGains (float leftGain, float rightGain) override
    {
        gains[0] = leftGain;
        gains[1] = rightGain;
    }

    void reset() override
    {
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        const auto numFramesToDo = destBuffer.getNumFrames();
        choc::buffer::FrameCount startFrame = 0;
        auto framesRemaining = numFramesToDo;

        for (;;)
        {
            const auto numFramesThisChunk = std::min (framesRemaining, chunkSize);

            if (! readChunk (destBuffer.getFrameRange ({ startFrame, startFrame + numFramesThisChunk })))
                return false;

            startFrame += numFramesThisChunk;
            framesRemaining -= numFramesThisChunk;

            if (startFrame == numFramesToDo)
                break;
        }

        if (gains[0] != 1.0f || gains[1] != 1.0f)
        {
            choc::buffer::applyGain (destBuffer.getChannel (0), gains[0]);

            if (destBuffer.getNumChannels() > 1)
                choc::buffer::applyGain (destBuffer.getChannel (1), gains[1]);
        }

        return true;
    }

    static constexpr choc::buffer::FrameCount chunkSize = 256;
    const int numChannels;
    const double destSampleRate;
    const double sourceSampleRate { source->getSampleRate() };
    const double sampleRatio { sourceSampleRate / destSampleRate  };

    src::SRC_STATE* src_state = nullptr;

    choc::buffer::ChannelArrayBuffer<float> scratchBuffer                   { choc::buffer::createChannelArrayBuffer (numChannels, chunkSize, [] { return 0.0f; }) };
    choc::buffer::InterleavedBuffer<float> interleavedInputScratchBuffer    { choc::buffer::createInterleavedBuffer (numChannels, chunkSize, [] { return 0.0f; }) };
    choc::buffer::InterleavedBuffer<float> interleavedOutputScratchBuffer   { interleavedInputScratchBuffer };

    double speedRatio = 1.0, readPosition = 0.0;
    float gains[2] = { 1.0f, 1.0f };
    bool failedToRead = false;

    SampleCount getReadPosition() const
    {
        return static_cast<SampleCount> (readPosition + 0.5);
    }

    static long srcReadCallback (void* data, float** destInterleavedSampleData)
    {
        return static_cast<HighQualityResamplerReader*> (data)->srcReadCallback (destInterleavedSampleData);
    }

    long srcReadCallback (float** destInterleavedSampleData)
    {
        const auto numFramesToRead = interleavedInputScratchBuffer.getSize().numFrames;

        // Read data in to temp buffer
        auto scratchView = scratchBuffer.getView();

        // If the reader fails, we can't bail out or SRC will hang so just give it an empty buffer and pass the fail via a flag


        if (failedToRead = ! source->readSamples (scratchView); failedToRead)
            scratchView.clear();

        // Interleave
        choc::buffer::copy (interleavedInputScratchBuffer, scratchBuffer);
        *destInterleavedSampleData = interleavedInputScratchBuffer.getView().data.data;

        return static_cast<long> (numFramesToRead);
    }

    bool readChunk (const choc::buffer::ChannelArrayView<float>& destBuffer)
    {
        assert (destBuffer.getNumFrames() > 0);
        assert (destBuffer.getNumFrames() <= chunkSize);
        assert (numChannels == (int) destBuffer.getNumChannels());
        const auto numFramesToDo = destBuffer.getNumFrames();
        const auto ratio = sampleRatio * speedRatio;
        assert (ratio > 0.0);

        const auto numRead = src_callback_read (src_state, 1.0 / ratio,
                                                static_cast<long> (numFramesToDo),
                                                interleavedOutputScratchBuffer.getView().data.data);

        if (failedToRead
            || static_cast<decltype (numFramesToDo)> (numRead) != numFramesToDo)
        {
            destBuffer.clear();
            return false;
        }

        choc::buffer::copy (destBuffer, interleavedOutputScratchBuffer.getStart (numFramesToDo));
        readPosition += numFramesToDo * speedRatio;

        return true;
    }
};

class TimeStretchReaderBase : public SingleInputAudioReader

{
public:
    TimeStretchReaderBase (std::unique_ptr<AudioReader> input)
        : SingleInputAudioReader (std::move (input))
    {
    }

    virtual ~TimeStretchReaderBase() = default;
    virtual void setSpeed (double speedRatio) = 0;
    virtual void setPitch (double semitones) = 0;
};

class TimeStretchReader final   : public TimeStretchReaderBase
{
public:
    TimeStretchReader (std::unique_ptr<AudioReader> input,
                       TimeStretcher::Mode mode,
                       TimeStretcher::ElastiqueProOptions elastiqueProOptions)
        : TimeStretchReaderBase (std::move (input)), numChannels ((int) source->getNumChannels())
    {
        timeStretcher.initialise (source->getSampleRate(), chunkSize, numChannels,
                                  mode, elastiqueProOptions, true);
        latencySamples = timeStretcher.getLatencySamples();
        inputFifo.setSize (numChannels, timeStretcher.getMaxFramesNeeded() + 1);
        outputFifo.setSize (numChannels, timeStretcher.getMaxFramesNeeded() + 1);

        source->setPosition (getReadPosition());
        timeStretcher.reset();
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
        inputFifo.reset();
        outputFifo.reset();
        primeStretcher();
    }

    SampleCount getPosition() override
    {
        return getReadPosition();
    }

    void setPosition (SampleCount t) override
    {
        if (std::abs (t - getReadPosition()) <= 10)
            return;

        readPosition = (double) t;

        source->setPosition (t);
        timeStretcher.reset();
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
        inputFifo.reset();
        outputFifo.reset();
        primeStretcher();
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, getSampleRate()));
    }

    void reset() override
    {
    }

    void setSpeed (double speedRatio) override
    {
        if (playbackSpeedRatio == speedRatio)
            return;

        playbackSpeedRatio = speedRatio;
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
    }

    void setPitch (double semitones) override
    {
        if (semitonesShift == semitones)
            return;

        semitonesShift = semitones;
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
    }

    void setSpeedAndPitch (double speedRatio, double semitones)
    {
        playbackSpeedRatio = speedRatio;
        semitonesShift = semitones;

        [[ maybe_unused ]] const bool ok = timeStretcher.setSpeedAndPitch ((float) (1.0 / speedRatio), (float) semitonesShift);
        assert (ok);
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        assert (numChannels == (int) destBuffer.getNumChannels());
        const auto numFramesToDo = destBuffer.getNumFrames();

        for (;;)
        {
            // If there are enough output samples in the fifo, read them out
            if (outputFifo.getNumReady() >= int (numFramesToDo))
            {
                auto destAudioBuffer = toAudioBuffer (destBuffer);
                outputFifo.read (destAudioBuffer, 0);
                break;
            }

            if (! feedAndProcess())
                return false;
        }

        readPosition += numFramesToDo * playbackSpeedRatio;

        return true;
    }

    static constexpr int chunkSize = 256;
    const int numChannels;
    int latencySamples = 0;
    TimeStretcher timeStretcher;
    AudioFifo inputFifo { numChannels, chunkSize }, outputFifo { numChannels, chunkSize };
    double playbackSpeedRatio = 1.0, semitonesShift = 0.0, readPosition = 0.0;

    SampleCount getReadPosition() const
    {
        return static_cast<SampleCount> (readPosition + 0.5);
    }

    // Reads source audio, feeds it to the stretcher, and produces output into the FIFO
    bool feedAndProcess()
    {
        const auto numThisTime = timeStretcher.getFramesNeeded();

        if (numThisTime > 0)
        {
            AudioScratchBuffer scratchBuffer (numChannels, numThisTime);
            scratchBuffer.buffer.clear();
            auto scratchView = toBufferView (scratchBuffer.buffer);

            if (! source->readSamples (scratchView))
                return false;

            inputFifo.write (scratchBuffer.buffer);
        }

        // N.B. processData only ever writes up to chunkSize frames to the output FIFO
        // so that's all the space that needs to be free, not numThisTime
        assert (inputFifo.getNumReady() >= numThisTime);
        assert (outputFifo.getFreeSpace() >= chunkSize);
        timeStretcher.processData (inputFifo, numThisTime, outputFifo);

        return true;
    }

    // Pre-feeds real audio into the stretcher and discards the initial output
    // to handle the stretcher's startup latency locally
    void primeStretcher()
    {
        if (latencySamples <= 0)
            return;

        // Back up the source to provide real audio context for the warmup
        const auto position = static_cast<SampleCount> (readPosition);
        const auto backupPos = std::max (SampleCount (0), position - latencySamples);
        source->setPosition (backupPos);

        // The stretcher's output lags its input by latencySamples so to line the next
        // output frame up with readPosition, the frames between backupPos and
        // readPosition have to be discarded as well as the latency region itself
        const auto numToDiscard = static_cast<int> (position - backupPos) + latencySamples;
        int outputDiscarded = 0;

        while (outputDiscarded < numToDiscard)
        {
            if (! feedAndProcess())
                break;

            const int available = outputFifo.getNumReady();
            const int toDiscard = std::min (numToDiscard - outputDiscarded, available);

            if (toDiscard > 0)
            {
                AudioScratchBuffer discardBuf (numChannels, toDiscard);
                outputFifo.read (discardBuf.buffer, 0, toDiscard);
                outputDiscarded += toDiscard;
            }
        }
    }
};

class ReadAheadTimeStretchReader final  : public TimeStretchReaderBase
{
public:
    ReadAheadTimeStretchReader (std::unique_ptr<AudioReader> input,
                                TimeStretcher::Mode mode,
                                TimeStretcher::ElastiqueProOptions elastiqueProOptions,
                                int blockSize)
        : TimeStretchReaderBase (std::move (input)), numChannels ((int) source->getNumChannels()),
          chunkSize (std::min (blockSize, 1024)) // Elastique can only support up to 1024
    {
        timeStretcher.initialise (source->getSampleRate(), chunkSize, numChannels,
                                  mode, elastiqueProOptions, true);
        latencySamples = timeStretcher.getLatencySamples();

        source->setPosition (getReadPosition());
        timeStretcher.reset();
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
        primeStretcher();
    }

    SampleCount getPosition() override
    {
        return getReadPosition();
    }

    void setPosition (SampleCount t) override
    {
        if (std::abs (t - getReadPosition()) <= 10)
            return;

        readPosition = (double) t;

        source->setPosition (t);
        timeStretcher.reset();
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
        primeStretcher();
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, getSampleRate()));
    }

    void reset() override
    {
    }

    void setSpeed (double speedRatio) override
    {
        if (playbackSpeedRatio == speedRatio)
            return;

        playbackSpeedRatio = speedRatio;
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
    }

    void setPitch (double semitones) override
    {
        if (semitonesShift == semitones)
            return;

        semitonesShift = semitones;
        setSpeedAndPitch (playbackSpeedRatio, semitonesShift);
    }

    void setSpeedAndPitch (double speedRatio, double semitones)
    {
        playbackSpeedRatio = speedRatio;
        semitonesShift = semitones;

        [[ maybe_unused ]] const bool ok = timeStretcher.setSpeedAndPitch ((float) (1.0 / speedRatio), (float) semitonesShift);
        assert (ok);
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        assert (numChannels == (int) destBuffer.getNumChannels());
        const auto numFramesToDo = static_cast<int> (destBuffer.getNumFrames());
        int startFrame = 0;

        // Always push one block to keep the input fifo stoked but don't do this for every chunk unless required
        if (const auto numToPush = timeStretcher.getFramesRecomended(); numToPush > 0)
            if (! readSourceAndPushFrames (numToPush))
                return false;

        for (auto numFramesLeft = numFramesToDo; numFramesLeft > 0;)
        {
            const auto maxNumFramesThisTime = std::min (chunkSize, numFramesLeft);

            // Read the number of samples we need
            {
                auto destAudioBuffer = toAudioBuffer (destBuffer.getFrameRange (createFrameRange (startFrame, startFrame + maxNumFramesThisTime)));
                const int numRead = timeStretcher.popData (destAudioBuffer.getArrayOfWritePointers(), maxNumFramesThisTime);

                if (numRead == 0)
                {
                    destBuffer.clear();
                    return false;
                }

                startFrame += numRead;
                numFramesLeft -= numRead;
            }

            if (numFramesLeft > 0 && timeStretcher.requiresMoreFrames())
                if (const auto numToPush = timeStretcher.getFramesRecomended(); numToPush > 0)
                    if (! readSourceAndPushFrames (numToPush))
                        return false;
        }

        readPosition += numFramesToDo * playbackSpeedRatio;

        return true;
    }

    const int numChannels, chunkSize = 1024;
    int latencySamples = 0;
    ReadAheadTimeStretcher timeStretcher { 3 };
    double playbackSpeedRatio = 1.0, semitonesShift = 0.0, readPosition = 0.0;

    SampleCount getReadPosition() const
    {
        return static_cast<SampleCount> (readPosition + 0.5);
    }

    bool readSourceAndPushFrames (int numSourceFrames)
    {
        if (numSourceFrames <= 0)
            return true;

        // Read samples from source and push to stretcher if capacity
        AudioScratchBuffer scratchBuffer (numChannels, numSourceFrames);
        scratchBuffer.buffer.clear();
        auto scratchView = toBufferView (scratchBuffer.buffer);

        if (! source->readSamples (scratchView))
            return false;

        return timeStretcher.pushData (scratchBuffer.buffer.getArrayOfReadPointers(), numSourceFrames) == numSourceFrames;
    }

    // Pre-feeds real audio into the stretcher and discards initial output
    // to handle the stretcher's startup latency locally
    void primeStretcher()
    {
        if (latencySamples <= 0)
            return;

        const auto position = static_cast<SampleCount> (readPosition);
        const auto backupPos = std::max (SampleCount (0), position - latencySamples);
        source->setPosition (backupPos);

        // The stretcher's output lags its input by latencySamples so to line the next
        // output frame up with readPosition, the frames between backupPos and
        // readPosition have to be discarded as well as the latency region itself
        const auto numToDiscard = static_cast<int> (position - backupPos) + latencySamples;
        int outputDiscarded = 0;

        while (outputDiscarded < numToDiscard)
        {
            if (const auto numToPush = timeStretcher.getFramesRecomended(); numToPush > 0)
                readSourceAndPushFrames (numToPush);

            // Only ever discard up to the target so the stretcher isn't left ahead of readPosition
            const int numThisTime = std::min (chunkSize, numToDiscard - outputDiscarded);
            AudioScratchBuffer discardBuf (numChannels, numThisTime);
            const int numRead = timeStretcher.popData (discardBuf.buffer.getArrayOfWritePointers(), numThisTime);

            if (numRead <= 0)
                break;

            outputDiscarded += numRead;
        }
    }
};

struct WarpedTime
{
    TimePosition position;
    double stretchRatio = 1.0;
};

inline WarpedTime warpTime (const WarpMap& map, TimePosition time)
{
    if (map.empty())
        return { time, 1.0 };

    assert (map.size() > (size_t) 1);
    WarpPoint startMarker, endMarker;

    auto first = map.front();
    auto last  = map.back();

    if (time <= first.warpTime) //below or on the 1st marker
    {
        const auto durationBefore = time - first.warpTime;
        return { toPosition (-durationBefore), 1.0 };
    }
    else if (time > last.warpTime) // after the last marker
    {
        const auto durationBeyondEnd = time - last.warpTime;
        return { last.sourceTime + durationBeyondEnd, 1.0 };
    }
    else
    {
        size_t index = 0;
        auto numMarkers = map.size();

        while (index < numMarkers && map[index].warpTime < time)
            index++;

        if (index > 0)
            startMarker = map[index - 1];

        endMarker = map[index];
    }

    const auto sourceDuration = endMarker.sourceTime - startMarker.sourceTime;
    const auto warpedDuration = endMarker.warpTime - startMarker.warpTime;

    TimePosition sourcePosition;

    if (warpedDuration == 0.0s)
        return { 0s, 1.0 };

    const double warpProportion = (time - startMarker.warpTime) / warpedDuration;
    sourcePosition = startMarker.sourceTime + (sourceDuration * warpProportion);
    const double ratio = sourceDuration / warpedDuration;

    return { sourcePosition, ratio };
}

//==============================================================================
/** Reads a source through a time-stretcher, following a warp map.

    If the clip loops, loopRange is the loop in warped time and positions in it count from its
    start, the same as a looped AudioFileCacheReader. The source must be looped by the source
    times of the loop (getSourceLoopRange), below the time-stretcher, so it plays one continuous
    stream through the loop points rather than being reset at each. This therefore reads the
    source as if it wasn't looped.
*/
class WarpReader final  : public SingleInputAudioReader
{
public:
    WarpReader (std::unique_ptr<AudioReader> input,
                WarpMap warpMap,
                SampleRange loopRangeToUse,
                TimeStretcher::Mode mode,
                TimeStretcher::ElastiqueProOptions options)
        : SingleInputAudioReader (std::make_unique<TimeStretchReader> (std::move (input), mode, options)),
          reader (static_cast<TimeStretchReader*> (source.get())), map (std::move (warpMap)),
          loopRange (loopRangeToUse), sourceLoopRange (getSourceLoopRange (map, loopRange, getSampleRate()))
    {
    }

    /** Returns the source samples a loop in warped time plays, which the source must loop. */
    static SampleRange getSourceLoopRange (const WarpMap& map, SampleRange loopRange, double sampleRate)
    {
        auto toSource = [&] (SampleCount warped) { return toSamples (warpTime (map, TimePosition::fromSamples (warped, sampleRate)).position, sampleRate); };

        return { toSource (loopRange.getStart()), toSource (loopRange.getEnd()) };
    }

    SampleCount getPosition() override
    {
        return readPosition;
    }

    void setPosition (TimePosition t) override
    {
        setPosition (toSamples (t, getSampleRate()));
    }

    void setPosition (SampleCount t) override
    {
        if (t == readPosition)
            return;

        readPosition = t;
        source->setPosition ((SampleCount) std::llround (getSourcePosition (t)));
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        if (const auto numFrames = (SampleCount) destBuffer.getNumFrames(); numFrames > 0)
        {
            // Plays the source this block covers, so the time-stretcher follows the warp map
            // however the block lines up with its markers and loop points, and doesn't drift from it
            const auto sourceStart = getSourcePosition (readPosition);
            readPosition += numFrames;
            reader->setSpeed ((getSourcePosition (readPosition) - sourceStart) / (double) numFrames);
        }

        return reader->readSamples (destBuffer);
    }

private:
    TimeStretchReader* reader = nullptr;
    const WarpMap map;
    const SampleRange loopRange, sourceLoopRange;
    SampleCount readPosition = 0;

    /** Returns the source position, in samples, to read a warped position from.
        A looped position carries on through the loops a source loop length at a time.
    */
    double getSourcePosition (SampleCount position)
    {
        if (loopRange.isEmpty())
            return toSourceSamples (position);

        const auto numLoops = (SampleCount) std::floor ((double) position / (double) loopRange.getLength());

        return (double) (numLoops * sourceLoopRange.getLength() - sourceLoopRange.getStart())
                + toSourceSamples (loopRange.getStart() + position - numLoops * loopRange.getLength());
    }

    double toSourceSamples (SampleCount warpedPosition)
    {
        const auto sampleRate = getSampleRate();
        return warpTime (map, TimePosition::fromSamples (warpedPosition, sampleRate)).position.inSeconds() * sampleRate;
    }
};


//==============================================================================
class PitchAdjustReader final   : public SingleInputAudioReader
{
public:
    PitchAdjustReader (std::unique_ptr<AudioReader> input,
                       TimeStretchReaderBase* timeStretcher,
                       const tempo::Sequence& fileTempoSequence)
        : SingleInputAudioReader (std::move (input)),
          timeStretchSource (timeStretcher),
          rootPitch (fileTempoSequence.getKeyAt (0s).pitch),
          syncToKey (true)
    {
        assert (timeStretchSource != nullptr);
    }

    PitchAdjustReader (std::unique_ptr<AudioReader> input,
                       TimeStretchReaderBase* timeStretcher,
                       float numSemitones)
        : SingleInputAudioReader (std::move (input)),
          timeStretchSource (timeStretcher),
          numSemitonesShift (numSemitones)
    {
        assert (timeStretchSource != nullptr);
    }

    void setKey (tempo::Key newKey)
    {
        key = newKey;
    }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        if (syncToKey)
        {
            int pitch = key.pitch;
            int transposeBase = pitch - rootPitch;

            while (transposeBase > 6)  transposeBase -= 12;
            while (transposeBase < -6) transposeBase += 12;

            timeStretchSource->setPitch (static_cast<double> (transposeBase));
        }
        else
        {
            timeStretchSource->setPitch (static_cast<double> (numSemitonesShift));
        }

        return SingleInputAudioReader::readSamples (destBuffer);
    }

    TimeStretchReaderBase* timeStretchSource;
    const int rootPitch = 60;
    tempo::Key key;

    bool syncToKey = false;
    float numSemitonesShift = 0.0f;
};


//==============================================================================
class TimeRangeReader final : public SingleInputAudioReader
{
public:
    TimeRangeReader (std::unique_ptr<ResamplerReader> input)
        : SingleInputAudioReader (std::move (input)),
          resamplerReader (static_cast<ResamplerReader*> (source.get()))
    {
    }

    TimeRangeReader (std::unique_ptr<TimeStretchReaderBase> input)
        : SingleInputAudioReader (std::move (input)),
          timeStretchSource (static_cast<TimeStretchReaderBase*> (source.get()))
    {
    }

    TimeRangeReader (std::unique_ptr<AudioReader> input,
                     TimeStretchReaderBase* timeStretcher)
        : SingleInputAudioReader (std::move (input)),
          timeStretchSource (timeStretcher)
    {
        assert (timeStretcher != nullptr);
    }

    bool read (TimeRange tr,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               TimeDuration editDuration,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        const auto numSourceSamples = toSamples (tr.getLength(), getSampleRate());

        if (numSourceSamples == 0)
        {
            destBuffer.clear();
            return true;
        }

        const auto blockSpeedRatio = (tr.getLength() / editDuration) * playbackSpeedRatio;

        if (timeStretchSource)
            timeStretchSource->setSpeed (blockSpeedRatio);
        else
            resamplerReader->setSpeedRatio (blockSpeedRatio);

        setPosition (tr.getStart());

        if (! isContiguous)
            reset();

        return readSamples (destBuffer);
    }

    ResamplerReader* resamplerReader = nullptr;
    TimeStretchReaderBase* timeStretchSource = nullptr;
};


//==============================================================================
class EditToClipTimeReader final    : public AudioReader
{
public:
    EditToClipTimeReader (std::unique_ptr<TimeRangeReader> input,
                          TimeRange sourceTimeRange, TimeDuration offsetTime,
                          double speedRatioToUse)
        : source (std::move (input)),
          clipPosition (sourceTimeRange), offset (offsetTime),
          speedRatio (speedRatioToUse)
    {
    }

    /** Updates the clip's position and offset, e.g. after the clip has been trimmed.
        Returns true if this changes which source time is read for an Edit time.
    */
    bool setPlacement (TimeRange newClipPosition, TimeDuration newOffset)
    {
        // Trimming the start changes the start and offset by the same amount, but rounding errors mean
        // their difference can change slightly. This is well above those errors for any Edit time
        // but still less than a fifth of a sample at 192KHz, so doesn't miss a real change
        constexpr double tolerance = 1.0e-6;
        const bool sourceMappingChanged = ! almostEqual ((clipPosition.getStart() - offset).inSeconds(),
                                                         (newClipPosition.getStart() - newOffset).inSeconds(),
                                                         tolerance);
        clipPosition = newClipPosition;
        offset = newOffset;
        return sourceMappingChanged;
    }

    bool read (TimeRange editTimeRange,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               TimeDuration editDuration,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        const auto clipStartOffset = toDuration (clipPosition.getStart());
        TimeRange tr ((editTimeRange.getStart() - clipStartOffset) * speedRatio,
                      (editTimeRange.getEnd() - clipStartOffset) * speedRatio);
        tr = tr + (offset * speedRatio);
        const auto readOk = source->read (tr, destBuffer, editDuration, isContiguous, playbackSpeedRatio);

        // Clear samples outside of clip position
        // N.B. this shouldn't happen when using a clip combiner as the times should be clipped correctly
        if (! tr.isEmpty())
        {
            using choc::buffer::FrameCount;
            const auto timeToClearAtStart  = editTimeRange.contains (clipPosition.getStart()) ? clipPosition.getStart() - editTimeRange.getStart() : 0_td;
            const auto timeToClearAtEnd    = editTimeRange.contains (clipPosition.getEnd())   ? editTimeRange.getEnd() - clipPosition.getEnd()     : 0_td;

            const auto editTimeRangeLength = editTimeRange.getLength();
            const auto numFrames = destBuffer.getNumFrames();

            if (timeToClearAtStart > 0_td)
            {
                const auto numSamplesToClearAtStart = static_cast<FrameCount> (numFrames * (timeToClearAtStart / editTimeRangeLength) + 0.5);
                destBuffer.getStart (numSamplesToClearAtStart).clear();
            }

            if (timeToClearAtEnd > 0_td)
            {
                const auto numSamplesToClearAtEnd = static_cast<FrameCount> (numFrames * (timeToClearAtEnd / editTimeRangeLength) + 0.5);
                destBuffer.getEnd (numSamplesToClearAtEnd).clear();
            }
        }

        return readOk;
    }

    choc::buffer::ChannelCount getNumChannels() override    { return source->getNumChannels(); }
    SampleCount getPosition() override                      { return source->getPosition(); }
    void setPosition (SampleCount t) override               { source->setPosition (t); }
    void setPosition (TimePosition t) override              { source->setPosition (t); }
    void reset() override                                   { source->reset(); }
    double getSampleRate() override                         { return source->getSampleRate(); }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        assert (false && "Use the other read method that takes a time range");
        return source->readSamples (destBuffer);
    }

    std::unique_ptr<TimeRangeReader> source;
    TimeRange clipPosition;
    TimeDuration offset;
    const double speedRatio;
};


//==============================================================================
/** N.B. This has to assume a constant Edit tempo per block.
    The top level Edit player should chunk at tempo changes.

    If the clip loops, its source is looped below this, in source time (sourceLoopRange), so
    the time-stretcher plays one continuous stream through the loop points rather than
    being reset at each. This therefore reads the source times as if it wasn't looped.
*/
class BeatRangeReader final : public AudioReader
{
public:
    BeatRangeReader (std::unique_ptr<TimeRangeReader> input,
                     BeatRange loopRange_,
                     TimeRange sourceLoopRange_,
                     BeatDuration offset_,
                     std::shared_ptr<BeatDuration> dynamicOffset_,
                     tempo::Sequence::Position sourceSequencePosition_)
        : source (std::move (input)),
          loopRange (loopRange_), sourceLoopRange (sourceLoopRange_), offset (offset_),
          dynamicOffset (std::move (dynamicOffset_)),
          sourceSequencePosition (sourceSequencePosition_)
    {
        assert (dynamicOffset);
    }

    bool read (BeatRange br,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               TimeDuration editDuration,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        // Apply offset first
        const auto beatRangeToRead = br + offset - *dynamicOffset;

        return source->read ({ getSourceTime (beatRangeToRead.getStart()), getSourceTime (beatRangeToRead.getEnd()) },
                             destBuffer, editDuration, isContiguous, playbackSpeedRatio);
    }

    choc::buffer::ChannelCount getNumChannels() override    { return source->getNumChannels(); }
    SampleCount getPosition() override                      { return source->getPosition(); }
    void setPosition (SampleCount t) override               { source->setPosition (t); }
    void setPosition (TimePosition t) override              { source->setPosition (t); }
    void reset() override                                   { source->reset(); }
    double getSampleRate() override                         { return source->getSampleRate(); }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        return source->readSamples (destBuffer);
    }

private:
    std::unique_ptr<TimeRangeReader> source;
    const BeatRange loopRange;
    const TimeRange sourceLoopRange;
    const BeatDuration offset;
    std::shared_ptr<BeatDuration> dynamicOffset;
    tempo::Sequence::Position sourceSequencePosition;

    /** Returns the source time to read a beat from.
        A looped beat counts from the loop start, and the looped source wraps a time in to its
        loop the same way, so this counts on through the loops a source loop length at a time.
        That's the loop's length in the source's samples, so the two don't drift apart.
    */
    TimePosition getSourceTime (BeatPosition beat)
    {
        if (loopRange.isEmpty())
        {
            sourceSequencePosition.set (beat);
            return sourceSequencePosition.getTime();
        }

        const auto loopLength = loopRange.getLength().inBeats();
        const auto numLoops = std::floor (beat.inBeats() / loopLength);
        sourceSequencePosition.set (loopRange.getStart() + BeatDuration::fromBeats (beat.inBeats() - numLoops * loopLength));

        return toPosition (sourceSequencePosition.getTime() - sourceLoopRange.getStart()) + sourceLoopRange.getLength() * numLoops;
    }
};

//==============================================================================
class EditToClipBeatReader final    : public AudioReader
{
public:
    EditToClipBeatReader (std::unique_ptr<BeatRangeReader> input, BeatRange clipPosition_,
                          std::shared_ptr<BeatDuration> dynamicOffset_)
        : source (std::move (input)), clipPosition (clipPosition_),
          dynamicOffset (std::move (dynamicOffset_))
    {
        assert (dynamicOffset);
    }

    bool read (BeatRange editBeatRange,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               TimeDuration editDuration,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        const auto clipBeatRange = editBeatRange - toDuration (clipPosition.getStart());
        const auto readOk = source->read (clipBeatRange, destBuffer, editDuration, isContiguous, playbackSpeedRatio);

        utils::zeroSamplesOutsideClipRange (destBuffer, editBeatRange, clipPosition + *dynamicOffset);

        return readOk;
    }

    choc::buffer::ChannelCount getNumChannels() override    { return source->getNumChannels(); }
    SampleCount getPosition() override                      { return source->getPosition(); }
    void setPosition (SampleCount t) override               { source->setPosition (t); }
    void setPosition (TimePosition t) override              { source->setPosition (t); }
    void reset() override                                   { source->reset(); }
    double getSampleRate() override                         { return source->getSampleRate(); }

    bool readSamples (choc::buffer::ChannelArrayView<float>& destBuffer) override
    {
        jassertfalse;
        return source->readSamples (destBuffer);
    }

private:
    std::unique_ptr<BeatRangeReader> source;
    const BeatRange clipPosition;
    std::shared_ptr<BeatDuration> dynamicOffset;
};


//==============================================================================
class EditReader
{
public:
    EditReader (std::unique_ptr<EditToClipBeatReader> beatReader,
                std::unique_ptr<EditToClipTimeReader> timeReader)
        : editToClipBeatReader (std::move (beatReader)),
          editToClipTimeReader (std::move (timeReader))
    {
        assert ((editToClipBeatReader || editToClipTimeReader) && "Must supply one valid reader");
    }

    bool isBeatBased() const            { return editToClipBeatReader != nullptr; }
    bool isTimeBased() const            { return editToClipTimeReader != nullptr; }

    choc::buffer::ChannelCount getNumChannels() const
    {
        return editToClipBeatReader ? editToClipBeatReader->getNumChannels()
                                    : editToClipTimeReader->getNumChannels();
    }

    /** Updates a time-based reader's clip position and offset.
        Returns true if this changes which source time is read for an Edit time.
        @see EditToClipTimeReader::setPlacement
    */
    bool setPlacement (TimeRange clipPosition, TimeDuration offset)
    {
        if (editToClipTimeReader)
            return editToClipTimeReader->setPlacement (clipPosition, offset);

        return false;
    }

    bool read (BeatRange editBeatRange,
               TimeRange editTimeRange,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        const auto editDuration = editTimeRange.getLength();

        if (editToClipBeatReader)
            return editToClipBeatReader->read (editBeatRange, destBuffer, editDuration, isContiguous, playbackSpeedRatio);

        if (editToClipTimeReader)
            return editToClipTimeReader->read (editTimeRange, destBuffer, editDuration, isContiguous, playbackSpeedRatio);

        return false;
    }

private:
    std::unique_ptr<EditToClipBeatReader> editToClipBeatReader;
    std::unique_ptr<EditToClipTimeReader> editToClipTimeReader;
};

//==============================================================================
class SpeedFadeEditReader
{
public:
    SpeedFadeEditReader (std::unique_ptr<EditReader> editReader,
                         SpeedFadeDescription speedFadeDesc,
                         std::optional<tempo::Sequence::Position> editTempoPosition)
        : reader (std::move (editReader)),
          fadeDesc (speedFadeDesc),
          tempoPosition (std::move (editTempoPosition))
    {
        for (int i = (int) getNumChannels(); --i >= 0;)
        {
            resamplers.emplace_back (juce::LagrangeInterpolator());
            resamplers.back().reset();
        }
    }

    bool isBeatBased() const            { return reader->isBeatBased(); }
    bool isTimeBased() const            { return reader->isTimeBased(); }

    choc::buffer::ChannelCount getNumChannels() const
    {
        return reader->getNumChannels();
    }

    /** @see EditReader::setPlacement */
    bool setPlacement (TimeRange clipPosition, TimeDuration offset)
    {
        return reader->setPlacement (clipPosition, offset);
    }

    bool read (BeatRange editBeatRange,
               TimeRange editTimeRange,
               choc::buffer::ChannelArrayView<float>& destBuffer,
               bool isContiguous,
               double playbackSpeedRatio)
    {
        if (! shouldWarp() || editTimeRange.isEmpty())
            return reader->read (editBeatRange, editTimeRange, destBuffer, isContiguous, playbackSpeedRatio);

        const auto originalDuration = editTimeRange.getLength();
        std::tie (editBeatRange, editTimeRange) = warpTimeRanges (editBeatRange, editTimeRange);

        const auto editDuration = editTimeRange.getLength();
        const auto ratio = editDuration / originalDuration;

        const auto numChannels = destBuffer.getNumChannels();
        assert (numChannels <= (choc::buffer::ChannelCount) resamplers.size());
        assert (destBuffer.getNumChannels() == numChannels);

        const auto numFrames = destBuffer.getNumFrames();
        const int numSourceFramesToRead = static_cast<int> ((numFrames * ratio) + 0.5);
        AudioScratchBuffer sourceData ((int) numChannels, numSourceFramesToRead);
        auto sourceDataView = toBufferView (sourceData.buffer);
        sourceDataView.clear();
        const bool ok = reader->read (editBeatRange, editTimeRange, sourceDataView, isContiguous, playbackSpeedRatio);

        const auto resamplerRatio = static_cast<double> (numSourceFramesToRead) / numFrames;

        for (choc::buffer::ChannelCount channel = 0; channel < numChannels; ++channel)
        {
            if (channel < (choc::buffer::ChannelCount) resamplers.size())
            {
                const auto src = sourceData.buffer.getReadPointer ((int) channel);
                const auto dest = destBuffer.getIterator (channel).sample;

                auto& resampler = resamplers[(size_t) channel];
                resampler.process (resamplerRatio, src, dest, (int) numFrames);
            }
            else
            {
                destBuffer.getChannel (channel).clear();
            }
        }

        return ok;
    }

private:
    std::unique_ptr<EditReader> reader;

    SpeedFadeDescription fadeDesc;
    std::optional<tempo::Sequence::Position> tempoPosition;
    std::vector<juce::LagrangeInterpolator> resamplers;

    bool shouldWarp() const
    {
        return tempoPosition && ! fadeDesc.isEmpty();
    }

    std::pair<BeatRange, TimeRange> warpTimeRanges (BeatRange br, TimeRange tr)
    {
        assert (shouldWarp());
        tr = { warpTimePosition (tr.getStart()),
               warpTimePosition (tr.getEnd()) };

        tempoPosition->set (tr.getStart());
        const auto startBeat = tempoPosition->getBeats();
        tempoPosition->set (tr.getEnd());
        const auto endBeat = tempoPosition->getBeats();
        br = { startBeat, endBeat };

        return { br, tr };
    }

    TimePosition warpTimePosition (TimePosition tp)
    {
        if (! fadeDesc.inTimeRange.isEmpty()
            && fadeDesc.inTimeRange.containsInclusive (tp))
        {
            const auto prop = (tp - fadeDesc.inTimeRange.getStart()) / fadeDesc.inTimeRange.getLength();
            const auto newProp = rescale (fadeDesc.fadeInType, prop, true);
            return fadeDesc.inTimeRange.getStart() + (fadeDesc.inTimeRange.getLength() * newProp);
        }
        else if (! fadeDesc.outTimeRange.isEmpty()
                 && fadeDesc.outTimeRange.containsInclusive (tp))
        {
            const auto prop = (tp - fadeDesc.outTimeRange.getStart()) / fadeDesc.outTimeRange.getLength();
            const auto newProp = rescale (fadeDesc.fadeOutType, prop, false);
            return fadeDesc.outTimeRange.getStart() + (fadeDesc.outTimeRange.getLength() * newProp);
        }

        return tp;
    }

    static double rescale (AudioFadeCurve::Type t, double proportion, bool rampUp)
    {
        switch (t)
        {
            case AudioFadeCurve::convex:
                return rampUp ? (-2.0 * std::cos ((juce::MathConstants<double>::pi * proportion) / 2.0)) / juce::MathConstants<double>::pi + 1.0
                              : 1.0 - ((-2.0 * std::cos ((juce::MathConstants<double>::pi * (proportion - 1.0)) / 2.0)) / juce::MathConstants<double>::pi + 1.0);

            case AudioFadeCurve::concave:
                return rampUp ? proportion - (2.0 * std::sin ((juce::MathConstants<double>::pi * proportion) / 2.0)) / juce::MathConstants<double>::pi + (2.0 / juce::MathConstants<double>::pi)
                              : ((2.0 * std::sin ((juce::MathConstants<double>::pi * (proportion + 1.0)) / 2.0)) / juce::MathConstants<double>::pi) + proportion - (2.0 / juce::MathConstants<double>::pi);

            case AudioFadeCurve::sCurve:
                return rampUp ? (proportion / 2.0) - (std::sin (juce::MathConstants<double>::pi * proportion) / (2.0 * juce::MathConstants<double>::pi)) + 0.5
                              : std::sin (juce::MathConstants<double>::pi * proportion) / (2.0 * juce::MathConstants<double>::pi) + (proportion / 2.0);

            case AudioFadeCurve::linear:
            default:
                return rampUp ? (juce::square (proportion) * 0.5) + 0.5
                              : ((-juce::square (proportion - 1.0)) * 0.5) + 0.5;
        }
    }
};


//==============================================================================
//==============================================================================
struct WaveNode::PerChannelState
{
    PerChannelState()    { resampler.reset(); }

    juce::LagrangeInterpolator resampler;
    float lastSample = 0;
    bool resamplerNeedsPriming = true;
};


//==============================================================================
WaveNode::WaveNode (const AudioFile& af,
                    TimeRange editTime,
                    TimeDuration off,
                    TimeRange loop,
                    LiveClipLevel level,
                    double speed,
                    const ChannelConfiguration& channelSetToUse,
                    const ChannelConfiguration& destChannelsToFill,
                    ProcessState& ps,
                    EditItemID itemIDToUse,
                    bool isRendering,
                    std::shared_ptr<AudioClipPlayhead> playheadToUse)
   : TracktionEngineNode (ps),
     editPosition (editTime),
     loopSection (TimePosition::fromSeconds (loop.getStart().inSeconds() * speed),
                  TimePosition::fromSeconds (loop.getEnd().inSeconds() * speed)),
     offset (off),
     originalSpeedRatio (speed),
     editItemID (itemIDToUse),
     isOfflineRender (isRendering),
     audioFile (af),
     clipLevel (level),
     playhead (std::move (playheadToUse)),
     sourceChannels (channelSetToUse),
     destChannels (destChannelsToFill)
{
    setOptimisations ({ .prefetch = tracktion::graph::PrefetchBlock::no });
}

tracktion::graph::NodeProperties WaveNode::getNodeProperties()
{
    tracktion::graph::NodeProperties props;
    props.hasAudio = true;
    props.hasMidi = false;
    props.numberOfChannels = destChannels.getNumChannels();
    props.nodeID = (size_t) editItemID.getRawID();

    return props;
}

void WaveNode::prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info)
{
    reader = audioFile.engine->getAudioFileManager().cache.createReader (audioFile);
    outputSampleRate = info.sampleRate;
    editPositionInSamples = tracktion::toSamples ({ editPosition.getStart(), editPosition.getEnd() }, outputSampleRate);
    updateFileSampleRate();

    const int numChannelsToUse = std::max (sourceChannels.getNumChannels(), reader != nullptr ? reader->getNumChannels() : 0);
    replaceChannelStateIfPossible (info.nodeGraphToReplace, numChannelsToUse);

    if (! channelState)
    {
        channelState = std::make_shared<juce::OwnedArray<PerChannelState>>();

        if (reader != nullptr)
            for (int i = numChannelsToUse; --i >= 0;)
                channelState->add (new PerChannelState());
    }
}

bool WaveNode::isReadyToProcess()
{
    // Only check this whilst rendering or it will block whilst the proxies are being created
    if (! isOfflineRender)
        return true;

    // If the hash is 0 it means an empty file path which means a missing file so
    // this will never return a valid reader and we should just bail
    if (audioFile.isNull())
        return true;

    if (reader == nullptr)
    {
        reader = audioFile.engine->getAudioFileManager().cache.createReader (audioFile);

        if (reader == nullptr)
            return false;
    }

    if (audioFileSampleRate == 0.0 && ! updateFileSampleRate())
        return false;

    return true;
}

void WaveNode::process (ProcessContext& pc)
{
    SCOPED_REALTIME_CHECK
    assert (outputSampleRate == getSampleRate());

    //TODO: Might get a performance boost by pre-setting the file position in prepareForNextBlock
    processSection (pc, getTimelineSampleRange());
}

//==============================================================================
int64_t WaveNode::editPositionToFileSample (int64_t timelinePosition) const noexcept
{
    // Convert timelinePosition in samples to edit time
    return editTimeToFileSample (TimePosition::fromSamples (timelinePosition, outputSampleRate));
}

int64_t WaveNode::editTimeToFileSample (TimePosition editTime) const noexcept
{
    // N.B. floor rather than truncate so times before the clip start (which happen when a
    // block straddles it) round to the nearest sample like all the others
    return (int64_t) std::floor ((editTime - toDuration (editPosition.getStart() - offset)).inSeconds()
                                  * originalSpeedRatio * audioFileSampleRate + 0.5);
}

bool WaveNode::updateFileSampleRate()
{
    using namespace tracktion::graph;

    if (reader == nullptr)
        return false;

    audioFileSampleRate = reader->getSampleRate();

    if (audioFileSampleRate <= 0)
        return false;

    if (! loopSection.isEmpty())
        reader->setLoopRange ({ tracktion::toSamples (loopSection.getStart(), audioFileSampleRate),
                                tracktion::toSamples (loopSection.getEnd(), audioFileSampleRate) });

    return true;
}

void WaveNode::replaceChannelStateIfPossible (NodeGraph* nodeGraphToReplace, int numChannelsToUse)
{
    const auto nodeID = (size_t) editItemID.getRawID();
    assert (getNodeProperties().nodeID == nodeID);

    if (auto oldWaveNode = findNodeWithIDIfNonZero<WaveNode> (nodeGraphToReplace, nodeID))
        replaceChannelStateIfPossible (*oldWaveNode, numChannelsToUse);
}

void WaveNode::replaceChannelStateIfPossible (WaveNode& other, int numChannelsToUse)
{
    if (other.editItemID != editItemID)
        return;

    if (! other.channelState)
        return;

    if (other.channelState->size() == numChannelsToUse)
        channelState = other.channelState;
}

void WaveNode::processSection (ProcessContext& pc, juce::Range<int64_t> timelineRange)
{
    const auto sectionEditTime = tracktion::timeRangeFromSamples (timelineRange, outputSampleRate);

    if (reader == nullptr
         || sectionEditTime.getEnd() <= editPosition.getStart()
         || sectionEditTime.getStart() >= editPosition.getEnd())
        return;

    SCOPED_REALTIME_CHECK

    if (audioFileSampleRate == 0.0 && ! updateFileSampleRate())
        return;

    const auto fileStart       = editTimeToFileSample (sectionEditTime.getStart());
    const auto fileEnd         = editTimeToFileSample (sectionEditTime.getEnd());
    const auto numFileSamples  = (int) (fileEnd - fileStart);

    if (playhead != nullptr)
    {
        auto fileTime = TimePosition::fromSamples (fileStart, audioFileSampleRate);

        if (! loopSection.isEmpty() && fileTime >= loopSection.getStart())
        {
            const auto loopLen = loopSection.getLength().inSeconds();
            const auto pastStart = (fileTime - loopSection.getStart()).inSeconds();
            fileTime = loopSection.getStart() + TimeDuration::fromSeconds (std::fmod (pastStart, loopLen));
        }

        playhead->setPosition (fileTime);
    }

    reader->setReadPosition (fileStart);

    auto destBuffer = pc.buffers.audio;
    auto numFrames = destBuffer.getNumFrames();
    auto numChannels = (choc::buffer::ChannelCount) destChannels.size();
    assert (pc.buffers.audio.getNumChannels() == numChannels);

    // The resampler's output lags its input by its base latency, so read that many extra
    // frames and feed the resampler from that far in. After a reset, the skipped frames
    // prime its history so the first output frame lines up with fileStart
    constexpr int resamplerLatency = static_cast<int> (juce::LagrangeInterpolator::getBaseLatency());
    const auto numFileSamplesToRead = numFileSamples + resamplerLatency + 2;

    AudioScratchBuffer fileData ((int) numChannels, numFileSamplesToRead);

    uint32_t lastSampleFadeLength = 0;

    if (numFileSamples > 0)
    {
        SCOPED_REALTIME_CHECK

        if (reader->readSamples (numFileSamplesToRead, fileData.buffer, destChannels, 0,
                                 sourceChannels,
                                 isOfflineRender ? 5000 : 3))
        {
            if (! getPlayHeadState().isContiguousWithPreviousBlock() && ! getPlayHeadState().isFirstBlockOfLoop())
                lastSampleFadeLength = std::min (numFrames, 40u);
        }
        else
        {
            lastSampleFadeLength = std::min (numFrames, 40u);
            fileData.buffer.clear();
        }
    }
    else
    {
        lastSampleFadeLength = std::min (numFrames, 40u);

        for (choc::buffer::ChannelCount channel = 0; channel < numChannels; ++channel)
        {
            if (channel >= (choc::buffer::ChannelCount) channelState->size())
                continue;

            auto& state = *channelState->getUnchecked ((int) channel);

            if (state.lastSample == 0.0)
                continue;

            const auto dest = destBuffer.getIterator (channel).sample;

            for (uint32_t i = 0; i < lastSampleFadeLength; ++i)
            {
                auto alpha = static_cast<float> (i) / static_cast<float> (lastSampleFadeLength);
                dest[i] = state.lastSample * (1.0f - alpha);
            }
        }

        for (auto state : *channelState)
        {
            state->resampler.reset();
            state->resamplerNeedsPriming = true;
            state->lastSample = 0.0;
        }

        return;
    }

    auto ratio = numFileSamples / (double) numFrames;

    if (ratio <= 0.0)
        return;

    float gains[2];

    // For stereo, use the pan, otherwise ignore it
    if (numChannels == 2)
        clipLevel.getLeftAndRightGains (gains[0], gains[1]);
    else
        gains[0] = gains[1] = clipLevel.getGainIncludingMute();

    if (getPlayHead().isUserDragging())
    {
        gains[0] *= 0.4f;
        gains[1] *= 0.4f;
    }

    for (choc::buffer::ChannelCount channel = 0; channel < numChannels; ++channel)
    {
        if (channel < (choc::buffer::ChannelCount) channelState->size())
        {
            const auto src = fileData.buffer.getReadPointer ((int) channel);
            const auto dest = destBuffer.getIterator (channel).sample;

            auto& state = *channelState->getUnchecked ((int) channel);

            if (std::exchange (state.resamplerNeedsPriming, false))
            {
                float discarded[resamplerLatency];
                state.resampler.process (1.0, src, discarded, resamplerLatency);
            }

            state.resampler.processAdding (ratio, src + resamplerLatency, dest, (int) numFrames, gains[channel & 1]);

            if (lastSampleFadeLength > 0)
            {
                for (uint32_t i = 0; i < lastSampleFadeLength; ++i)
                {
                    auto alpha = static_cast<float> (i) / static_cast<float> (lastSampleFadeLength);
                    dest[i] = alpha * dest[i] + state.lastSample * (1.0f - alpha);
                }
            }

            state.lastSample = dest[numFrames - 1];
        }
        else
        {
            // This path gets taken if more dest channels are requested than source channels provided
            destBuffer.getChannel (channel).clear();
        }
    }

    // Silence any samples before or after our edit time range
    // N.B. this shouldn't happen when using a clip combiner as the times should be clipped correctly
    {
        auto numSamplesToClearAtStart = std::min (editPositionInSamples.getStart() - timelineRange.getStart(), (SampleCount) destBuffer.getNumFrames());
        auto numSamplesToClearAtEnd = std::min (timelineRange.getEnd() - editPositionInSamples.getEnd(), (SampleCount) destBuffer.getNumFrames());

        if (numSamplesToClearAtStart > 0)
            destBuffer.getStart ((choc::buffer::FrameCount) numSamplesToClearAtStart).clear();

        if (numSamplesToClearAtEnd > 0)
            destBuffer.getEnd ((choc::buffer::FrameCount) numSamplesToClearAtEnd).clear();
    }
}


//==============================================================================
//==============================================================================
WaveNodeRealTime::WaveNodeRealTime (const AudioFile& af,
                                    TimeRange editTime,
                                    TimeDuration off,
                                    TimeRange loop,
                                    LiveClipLevel level,
                                    double speed,
                                    const ChannelConfiguration& channelSetToUse,
                                    const ChannelConfiguration& destChannelsToFill,
                                    ProcessState& ps,
                                    EditItemID itemIDToUse,
                                    bool isRendering,
                                    ResamplingQuality resamplingQualityToUse,
                                    SpeedFadeDescription speedDesc,
                                    std::optional<tempo::Sequence::Position> editTempoSeq,
                                    TimeStretcher::Mode mode,
                                    TimeStretcher::ElastiqueProOptions options,
                                    float pitchChange,
                                    ReadAhead readAhead_,
                                    std::shared_ptr<AudioClipPlayhead> playheadToUse)
    : TracktionEngineNode (ps),
      editPositionTime (editTime),
      loopSectionTime (loop.rescaled (loop.getStart(), speed)),
      offsetTime (off),
      speedRatio (speed),
      editItemID (itemIDToUse),
      isOfflineRender (isRendering),
      resamplingQuality (resamplingQualityToUse),
      audioFile (af),
      speedFadeDescription (std::move (speedDesc)),
      editTempoSequence (std::move (editTempoSeq)),
      timeStretcherMode (utils::replaceElastiqueWithDirectModeIfNotRendering (mode, isRendering)),
      elastiqueProOptions (options),
      clipLevel (level),
      playhead (std::move (playheadToUse)),
      channelsToUse (channelSetToUse),
      destChannels (destChannelsToFill),
      pitchChangeSemitones (pitchChange),
      readAhead (readAhead_)
{
    setOptimisations ({ .prefetch = tracktion::graph::PrefetchBlock::no });

    // This won't work with invalid or non-existent files!
    jassert (! audioFile.isNull());

    // The clip's position and offset aren't in the hash, so trimming or moving a playing clip
    // keeps its reader (and the resampler's history) rather than resetting it and fading in.
    // The reader is given the new placement in processSection, where a change to which source
    // time is read is treated as a jump. A speed fade's times are in the hash as they're Edit times
    auto removeRoundingError = [] (auto d) { return static_cast<float> (d.inSeconds()); };
    hash_combine (stateHash, removeRoundingError (loopSectionTime.getStart()));
    hash_combine (stateHash, removeRoundingError (loopSectionTime.getEnd()));
    hash_combine (stateHash, speedRatio);
    hash_combine (stateHash, editItemID.getRawID());
    hash_combine (stateHash, channelsToUse.getNumChannels());
    hash_combine (stateHash, destChannels.getNumChannels());
    hash_combine (stateHash, audioFile.getHash());
    hash_combine (stateHash, resamplingQualityToUse);
    hash_combine (stateHash, speedFadeDescription);
    hash_combine (stateHash, static_cast<int> (timeStretcherMode));
    hash_combine (stateHash, elastiqueProOptions.toString().hashCode());
    hash_combine (stateHash, pitchChangeSemitones);
}

WaveNodeRealTime::WaveNodeRealTime (BeatConfig c)
    : TracktionEngineNode (c.processState),
      editPositionBeats (c.editTime),
      loopSectionBeats (c.loopSection),
      offsetBeats (c.offset),
      editItemID (c.itemID),
      isOfflineRender (c.isOfflineRender),
      resamplingQuality (c.resamplingQuality),
      audioFile (c.audioFile),
      speedFadeDescription (std::move (c.speedFadeDescription)),
      editTempoSequence (std::move (c.editTempoSequence)),
      warpMap (std::move (c.warpMap)),
      timeStretcherMode (utils::replaceElastiqueWithDirectModeIfNotRendering (c.timeStretchMode, isOfflineRender)),
      elastiqueProOptions (c.elastiqueProOptions),
      clipLevel (c.liveClipLevel),
      playhead (std::move (c.playhead)),
      channelsToUse (c.sourceChannelsToUse),
      destChannels (c.destChannelsToFill),
      pitchChangeSemitones (c.pitchChangeSemitones),
      readAhead (c.readAhead),
      syncTempo (c.syncTempo),
      syncPitch (c.syncPitch)
{
    setOptimisations ({ .prefetch = tracktion::graph::PrefetchBlock::no });

    fileTempoSequence = std::make_shared<tempo::Sequence> (std::move (c.sourceFileTempoMap));
    fileTempoPosition = std::make_shared<tempo::Sequence::Position> (*fileTempoSequence);

    if (c.chordPitchSequence)
    {
        chordPitchSequence = std::make_shared<tempo::Sequence> (*c.chordPitchSequence);
        chordPitchPosition = std::make_shared<tempo::Sequence::Position> (*c.chordPitchSequence);
    }

    // This won't work with invalid or non-existent files!
    jassert (! audioFile.isNull());

    auto removeRoundingError = [] (auto d) { return static_cast<float> (d.inBeats()); };
    hash_combine (stateHash, removeRoundingError (editPositionBeats.getStart()));
    hash_combine (stateHash, removeRoundingError (editPositionBeats.getEnd()));
    hash_combine (stateHash, removeRoundingError (loopSectionBeats.getStart()));
    hash_combine (stateHash, removeRoundingError (loopSectionBeats.getEnd()));
    hash_combine (stateHash, removeRoundingError (offsetBeats));
    hash_combine (stateHash, editItemID.getRawID());
    hash_combine (stateHash, channelsToUse.getNumChannels());
    hash_combine (stateHash, destChannels.getNumChannels());
    hash_combine (stateHash, audioFile.getHash());
    hash_combine (stateHash, resamplingQuality);
    hash_combine (stateHash, speedFadeDescription);

    if (warpMap)
        hash_combine (stateHash, *warpMap);

    hash_combine (stateHash, static_cast<int> (timeStretcherMode));
    hash_combine (stateHash, elastiqueProOptions.toString().hashCode());

    hash_combine (stateHash, fileTempoSequence->hash());
    hash_combine (stateHash, syncTempo);
    hash_combine (stateHash, syncPitch);

    if (chordPitchSequence)
        hash_combine (stateHash, chordPitchSequence->hash());

    hash_combine (stateHash, pitchChangeSemitones);
}

WaveNodeRealTime::WaveNodeRealTime (const AudioFile& af,
                                    TimeStretcher::Mode mode,
                                    TimeStretcher::ElastiqueProOptions options,
                                    BeatRange editTime,
                                    BeatDuration off,
                                    BeatRange loop,
                                    LiveClipLevel level,
                                    const ChannelConfiguration& channelSetToUse,
                                    const ChannelConfiguration& destChannelsToFill,
                                    ProcessState& ps,
                                    EditItemID itemIDToUse,
                                    bool isRendering,
                                    ResamplingQuality resamplingQualityToUse,
                                    SpeedFadeDescription speedDesc,
                                    std::optional<tempo::Sequence::Position> editTempoSeq,
                                    std::optional<WarpMap> warp,
                                    tempo::Sequence sourceFileTempoMap,
                                    SyncTempo syncTempo_,
                                    SyncPitch syncPitch_,
                                    std::optional<tempo::Sequence> chordPitchSequence_,
                                    float pitchChange,
                                    ReadAhead readAhead_,
                                    std::shared_ptr<AudioClipPlayhead> playheadToUse)
    : TracktionEngineNode (ps),
      editPositionBeats (editTime),
      loopSectionBeats (loop),
      offsetBeats (off),
      editItemID (itemIDToUse),
      isOfflineRender (isRendering),
      resamplingQuality (resamplingQualityToUse),
      audioFile (af),
      speedFadeDescription (std::move (speedDesc)),
      editTempoSequence (std::move (editTempoSeq)),
      warpMap (std::move (warp)),
      timeStretcherMode (utils::replaceElastiqueWithDirectModeIfNotRendering (mode, isRendering)),
      elastiqueProOptions (options),
      clipLevel (level),
      playhead (std::move (playheadToUse)),
      channelsToUse (channelSetToUse),
      destChannels (destChannelsToFill),
      pitchChangeSemitones (pitchChange),
      readAhead (readAhead_)
{
    setOptimisations ({ .prefetch = tracktion::graph::PrefetchBlock::no });

    syncTempo = syncTempo_;
    syncPitch = syncPitch_;

    fileTempoSequence = std::make_shared<tempo::Sequence> (std::move (sourceFileTempoMap));
    fileTempoPosition = std::make_shared<tempo::Sequence::Position> (*fileTempoSequence);

    if (chordPitchSequence_)
    {
        chordPitchSequence = std::make_shared<tempo::Sequence> (*chordPitchSequence_);
        chordPitchPosition = std::make_shared<tempo::Sequence::Position> (*chordPitchSequence);
    }

    // This won't work with invalid or non-existent files!
    jassert (! audioFile.isNull());

    auto removeRoundingError = [] (auto d) { return static_cast<float> (d.inBeats()); };
    hash_combine (stateHash, removeRoundingError (editPositionBeats.getStart()));
    hash_combine (stateHash, removeRoundingError (editPositionBeats.getEnd()));
    hash_combine (stateHash, removeRoundingError (loopSectionBeats.getStart()));
    hash_combine (stateHash, removeRoundingError (loopSectionBeats.getEnd()));
    hash_combine (stateHash, removeRoundingError (offsetBeats));
    hash_combine (stateHash, editItemID.getRawID());
    hash_combine (stateHash, channelsToUse.getNumChannels());
    hash_combine (stateHash, destChannels.getNumChannels());
    hash_combine (stateHash, audioFile.getHash());
    hash_combine (stateHash, resamplingQualityToUse);
    hash_combine (stateHash, speedFadeDescription);

    if (warpMap)
        hash_combine (stateHash, *warpMap);

    hash_combine (stateHash, static_cast<int> (timeStretcherMode));
    hash_combine (stateHash, elastiqueProOptions.toString().hashCode());

    hash_combine (stateHash, fileTempoSequence->hash());
    hash_combine (stateHash, syncTempo);
    hash_combine (stateHash, syncPitch);

    if (chordPitchSequence)
        hash_combine (stateHash, chordPitchSequence->hash());

    hash_combine (stateHash, pitchChangeSemitones);
}

//==============================================================================
void WaveNodeRealTime::setDynamicOffsetBeats (BeatDuration newOffset)
{
    if (juce::approximatelyEqual (dynamicOffsetBeats->inBeats(), newOffset.inBeats()))
        return;

    (*dynamicOffsetBeats) = newOffset;
    isFirstBlock = true;
}

//==============================================================================
tracktion::graph::NodeProperties WaveNodeRealTime::getNodeProperties()
{
    tracktion::graph::NodeProperties props;
    props.hasAudio = true;
    props.hasMidi = false;
    props.numberOfChannels = destChannels.getNumChannels();
    props.nodeID = (size_t) editItemID.getRawID();
    return props;
}

void WaveNodeRealTime::prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info)
{
    outputSampleRate = info.sampleRate;
    outputBlockSize = info.blockSize;

    replaceStateIfPossible (info.nodeGraphToReplace);
    buildAudioReaderGraph();
}

bool WaveNodeRealTime::isReadyToProcess()
{
    // Only check this whilst rendering or it will block whilst the proxies are being created
    if (! isOfflineRender)
        return true;

    // If the hash is 0 it means an empty file path which means a missing file so
    // this will never return a valid reader and we should just bail
    if (audioFile.isNull())
        return true;

    return buildAudioReaderGraph();
}

void WaveNodeRealTime::process (ProcessContext& pc)
{
    SCOPED_REALTIME_CHECK
    assert (outputSampleRate == getSampleRate());

    //TODO: Might get a performance boost by pre-setting the file position in prepareForNextBlock
    processSection (pc);
}

//==============================================================================
bool WaveNodeRealTime::buildAudioReaderGraph()
{
    if (editReader)
        return true;

    AudioFileCache::Reader::Ptr fileCacheReader;

    // Try creating a MemoryMappedFileReader first for compressed formats
    if (audioFile.getInfo().needsCachedProxy)
    {
        if (auto bufferedFileReader = audioFile.engine->getBufferedAudioFileManager().get (audioFile.getFile()))
        {
            fileCacheReader = audioFile.engine->getAudioFileManager().cache.createAudioFormatReaderWithTimeout ([&bufferedFileReader] (juce::TimeSliceThread&, int) mutable -> std::unique_ptr<AudioFormatReaderWithTimeout>
                                                                                                  {
                                                                                                      return std::make_unique<BufferedFileReaderWrapper> (std::move (bufferedFileReader));
                                                                                                  });
        }
    }

    if (! fileCacheReader)
        fileCacheReader = audioFile.engine->getAudioFileManager().cache.createReader (audioFile);

    if (fileCacheReader == nullptr || fileCacheReader->getSampleRate() == 0.0)
        return false;

    auto audioFileCacheReader = std::make_unique<AudioFileCacheReader> (std::move (fileCacheReader), isOfflineRender ? 5s : 0ms,
                                                                        destChannels, channelsToUse);
    const bool isBeatBased = syncTempo == SyncTempo::yes || syncPitch == SyncPitch::yes;
    auto sourceLoopRange = loopSectionTime;

    // Beat-based clips loop their source in time here too, below the time-stretcher, so it plays one
    // continuous stream through the loop points rather than being reset at each (see BeatRangeReader).
    // It's rounded to the file's samples as that's how it loops
    if (isBeatBased && ! loopSectionBeats.isEmpty())
    {
        const auto fileSampleRate = audioFileCacheReader->getSampleRate();
        const auto loopSamples = toSamples (toTime (*fileTempoSequence, loopSectionBeats), fileSampleRate);
        sourceLoopRange = { TimePosition::fromSamples (loopSamples.getStart(), fileSampleRate),
                            TimePosition::fromSamples (loopSamples.getEnd(), fileSampleRate) };
    }

    std::unique_ptr<AudioReader> loopReader;

    if (warpMap)
    {
        // With a warp map, the loop is in warped time. The source is looped by its source times, below
        // the WarpReader's time-stretcher, so that plays one continuous stream through the loop points too
        const auto fileSampleRate = audioFileCacheReader->getSampleRate();
        const auto warpedLoopRange = toSamples (sourceLoopRange, fileSampleRate);
        audioFileCacheReader->reader->setLoopRange (WarpReader::getSourceLoopRange (*warpMap, warpedLoopRange, fileSampleRate));
        loopReader = std::make_unique<WarpReader> (std::move (audioFileCacheReader), std::move (*warpMap), warpedLoopRange, timeStretcherMode, elastiqueProOptions);
    }
    else
    {
        audioFileCacheReader->setLoopRange (sourceLoopRange);
        loopReader = std::move (audioFileCacheReader);
    }

    const bool timestretchDisabled = timeStretcherMode == TimeStretcher::Mode::disabled;
    std::unique_ptr<ResamplerReader> resamplerAudioReader;

    if (resamplingQuality == ResamplingQuality::lagrange)
        resamplerAudioReader    = std::make_unique<LagrangeResamplerReader> (std::move (loopReader), outputSampleRate);
    else
        resamplerAudioReader    = std::make_unique<HighQualityResamplerReader> (std::move (loopReader), outputSampleRate, resamplingQuality);

    resamplerReader = resamplerAudioReader.get();
    std::unique_ptr<TimeStretchReaderBase> timeStretchReader;

    if (! timestretchDisabled)
    {
        if (readAhead == ReadAhead::no)
            timeStretchReader = std::make_unique<TimeStretchReader> (std::move (resamplerAudioReader), timeStretcherMode, elastiqueProOptions);
        else
            timeStretchReader = std::make_unique<ReadAheadTimeStretchReader> (std::move (resamplerAudioReader), timeStretcherMode, elastiqueProOptions, outputBlockSize);
    }

    auto timeStretcher = timeStretchReader.get();
    std::unique_ptr<TimeRangeReader> timeRangeReader;
    std::unique_ptr<EditReader> basicEditReader;

    if (syncPitch == SyncPitch::yes)
    {
        assert (fileTempoSequence);
        auto pitchAdjuster = std::make_unique<PitchAdjustReader> (std::move (timeStretchReader), timeStretchReader.get(), *fileTempoSequence);
        pitchAdjustReader  = pitchAdjuster.get();
        timeRangeReader    = std::make_unique<TimeRangeReader> (std::move (pitchAdjuster), timeStretcher);
    }
    else
    {
        if (timestretchDisabled)
        {
            timeRangeReader    = std::make_unique<TimeRangeReader> (std::move (resamplerAudioReader));
        }
        else
        {
            if (pitchChangeSemitones != 0.0f)
            {
                auto pitchAdjuster = std::make_unique<PitchAdjustReader> (std::move (timeStretchReader), timeStretchReader.get(), pitchChangeSemitones);
                pitchAdjustReader  = pitchAdjuster.get();
                timeRangeReader    = std::make_unique<TimeRangeReader> (std::move (pitchAdjuster), timeStretcher);
            }
            else
            {
                timeRangeReader    = std::make_unique<TimeRangeReader> (std::move (timeStretchReader), timeStretcher);
            }
        }
    }

    if (isBeatBased)
    {
        assert (fileTempoSequence);
        auto beatRangeReader    = std::make_unique<BeatRangeReader> (std::move (timeRangeReader),
                                                                     loopSectionBeats, sourceLoopRange, offsetBeats, dynamicOffsetBeats, *fileTempoPosition);
        auto editToClipBeatReader    = std::make_unique<EditToClipBeatReader> (std::move (beatRangeReader), editPositionBeats, dynamicOffsetBeats);
        basicEditReader = std::make_unique<EditReader> (std::move (editToClipBeatReader), nullptr);
    }
    else
    {
        auto editToClipTimeReader = std::make_unique<EditToClipTimeReader> (std::move (timeRangeReader), editPositionTime, offsetTime, speedRatio);
        basicEditReader = std::make_unique<EditReader> (nullptr, std::move (editToClipTimeReader));
    }

    editReader = std::make_shared<SpeedFadeEditReader> (std::move (basicEditReader), speedFadeDescription, editTempoSequence);

    if (! channelState)
    {
        channelState = std::make_shared<std::vector<float>>();
        const int numChannelsToUse = std::max (channelsToUse.getNumChannels(), (int) (editReader->getNumChannels()));

        for (int i = numChannelsToUse; --i >= 0;)
            channelState->emplace_back (0.0f);
    }

    // If we've just created a new reader, this will be the first
    // block with it in so we need to fade the block in (unless we're rendering)
    isFirstBlock = ! isOfflineRender;

    return true;
}

void WaveNodeRealTime::replaceStateIfPossible (NodeGraph* nodeGraphToReplace)
{
    if (nodeGraphToReplace == nullptr)
        return;

    if (stateHash == 0)
        return;

    assert (getNodeProperties().nodeID == (size_t) editItemID.getRawID());

    if (auto oldWaveNode = findNodeWithID<WaveNodeRealTime> (*nodeGraphToReplace, (size_t) editItemID.getRawID()))
        replaceStateIfPossible (*oldWaveNode);
}

void WaveNodeRealTime::replaceStateIfPossible (WaveNodeRealTime& other)
{
    if (other.editItemID != editItemID)
        return;

    // This will be used to fade out the last block if the state hash is different
    channelState = other.channelState;
    lastReferenceSampleEnd = other.lastReferenceSampleEnd;

    if (other.stateHash != stateHash)
        return;

    fileTempoSequence = other.fileTempoSequence;
    fileTempoPosition = other.fileTempoPosition;
    resamplerReader = other.resamplerReader;
    editReader = other.editReader;
    pitchAdjustReader = other.pitchAdjustReader;
    dynamicOffsetBeats = other.dynamicOffsetBeats;
}

void WaveNodeRealTime::processSection (ProcessContext& pc)
{
    const auto sectionEditBeats = getEditBeatRange();
    const auto sectionEditTime = getEditTimeRange();

    // Check that the number of channels requested matches the destination buffer num channels
    assert (destChannels.getNumChannels() == (int) pc.buffers.audio.getNumChannels());

    if (editReader == nullptr)
        return;

    if (editReader->isTimeBased()
        && (sectionEditTime.getEnd() <= editPositionTime.getStart()
            || sectionEditTime.getStart() >= editPositionTime.getEnd()))
        return;

    if (editReader->isBeatBased()
        && (sectionEditBeats.getEnd() <= (editPositionBeats.getStart() + *dynamicOffsetBeats)
            || sectionEditBeats.getStart() >= (editPositionBeats.getEnd() + *dynamicOffsetBeats)))
      return;

    const bool sectionContainsStartOfClip = [&]
    {
        if (editReader->isTimeBased()
            && sectionEditTime.contains (editPositionTime.getStart()))
           return true;

        if (editReader->isBeatBased()
            && (sectionEditBeats.contains (editPositionBeats.getStart() + *dynamicOffsetBeats)))
           return true;

        return false;
    }();

    if (playhead != nullptr)
    {
        if (editReader->isTimeBased())
        {
            auto fileTime = (sectionEditTime.getStart() - toDuration (editPositionTime.getStart()) + offsetTime) * speedRatio;

            if (! loopSectionTime.isEmpty() && fileTime >= loopSectionTime.getStart())
            {
                const auto loopLen = loopSectionTime.getLength().inSeconds();
                const auto pastStart = (fileTime - loopSectionTime.getStart()).inSeconds();
                fileTime = loopSectionTime.getStart() + TimeDuration::fromSeconds (std::fmod (pastStart, loopLen));
            }

            playhead->setPosition (fileTime);
        }
        else if (fileTempoSequence != nullptr)
        {
            const auto offsetIntoClip = sectionEditBeats.getStart() - editPositionBeats.getStart() - *dynamicOffsetBeats;
            auto sourceBeats = BeatPosition::fromBeats (offsetIntoClip.inBeats() + offsetBeats.inBeats());

            if (! loopSectionBeats.isEmpty() && sourceBeats >= loopSectionBeats.getStart())
            {
                const auto loopLen = loopSectionBeats.getLength().inBeats();
                const auto pastStart = (sourceBeats - loopSectionBeats.getStart()).inBeats();
                sourceBeats = loopSectionBeats.getStart() + BeatDuration::fromBeats (std::fmod (pastStart, loopLen));
            }

            playhead->setPosition (fileTempoSequence->toTime (sourceBeats));
        }
    }

    auto destBuffer = pc.buffers.audio;
    const auto numFrames = destBuffer.getNumFrames();
    const auto numChannels = destBuffer.getNumChannels();

    // Calculate gains
    float gains[2];

    // For stereo, use the pan, otherwise ignore it
    if (numChannels == 2)
        clipLevel.getLeftAndRightGains (gains[0], gains[1]);
    else
        gains[0] = gains[1] = clipLevel.getGainIncludingMute();

    if (getPlayHead().isUserDragging())
    {
        gains[0] *= 0.4f;
        gains[1] *= 0.4f;
    }

    if (resamplerReader != nullptr)
        resamplerReader->setGains (gains[0], gains[1]);

    if (pitchAdjustReader != nullptr)
        pitchAdjustReader->setKey (getKeyToSyncTo (sectionEditTime.getStart()));

    // A reader shared with the node this replaced still has its placement, so update it here
    // rather than in prepareToPlay, where the old node might still be reading from it.
    // If the source time read has jumped, reset and fade as if the playhead had jumped
    const bool sourceMappingChanged = editReader->isTimeBased()
                                        && editReader->setPlacement (editPositionTime, offsetTime);

    // Changing the placement can also start or interrupt the clip without the playhead or source jumping
    const bool playheadIsContiguous = getPlayHeadState().isContiguousWithPreviousBlock();
    const bool wasPlaying = *lastReferenceSampleEnd == pc.referenceSampleRange.getStart();
    *lastReferenceSampleEnd = pc.referenceSampleRange.getEnd();
    bool startedPartWayThrough = false, wasInterrupted = false;

    if (editReader->isTimeBased())
    {
        // If the clip wasn't playing, its last sample is an old one and there was silence before this
        if (! wasPlaying)
            std::fill (channelState->begin(), channelState->end(), 0.0f);

        startedPartWayThrough = ! wasPlaying && playheadIsContiguous && ! sectionContainsStartOfClip && ! isOfflineRender;

        // If the start is now later in this section, there's silence up to it
        const bool startMovedAhead = playheadIsContiguous && sectionContainsStartOfClip
                                        && editPositionTime.getStart() > sectionEditTime.getStart();
        wasInterrupted = wasPlaying && (sourceMappingChanged || startMovedAhead);
    }

    // Read through the audio stack
    const auto isContiguous = playheadIsContiguous && ! sourceMappingChanged;
    uint32_t lastSampleFadeLength = ((isFirstBlock || startedPartWayThrough) && ! sectionContainsStartOfClip) ? std::min (numFrames, 10u) : 0;
    isFirstBlock = false;

    if (editReader->read (sectionEditBeats, sectionEditTime, pc.buffers.audio, isContiguous, getPlaybackSpeedRatio()))
    {
        const bool playheadJumped = ! isContiguous && (! getPlayHeadState().isFirstBlockOfLoop()) && (! sectionContainsStartOfClip);

        if (playheadJumped || wasInterrupted)
            lastSampleFadeLength = std::min (numFrames, 40u);
    }
    else
    {
        lastSampleFadeLength = std::min (numFrames, 40u);
        isFirstBlock = true; // Fade in the next block to avoid clicks
    }

    // Crossfade if a fade needs to be applied
    jassert (numChannels <= (choc::buffer::ChannelCount) channelState->size()); // this should always have been made big enough

    for (choc::buffer::ChannelCount channel = 0; channel < numChannels; ++channel)
    {
        if (channel < (choc::buffer::ChannelCount) channelState->size())
        {
            const auto dest = pc.buffers.audio.getIterator (channel).sample;

            auto& lastSample = (*channelState)[(size_t) channel];

            if (lastSampleFadeLength > 0)
            {
                for (uint32_t i = 0; i < lastSampleFadeLength; ++i)
                {
                    auto alpha = static_cast<float> (i) / static_cast<float> (lastSampleFadeLength);
                    dest[i] = alpha * dest[i] + lastSample * (1.0f - alpha);
                }
            }

            lastSample = dest[numFrames - 1];
        }
        else
        {
            destBuffer.getChannel (channel).clear();
        }
    }
}

tempo::Key WaveNodeRealTime::getKeyToSyncTo (TimePosition editPosition) const
{
    if (chordPitchPosition)
    {
        chordPitchPosition->set (editPosition);
        return chordPitchPosition->getKey();
    }

    return getKey();
}

} // namespace tracktion::inline engine
