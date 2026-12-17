/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_AUDIO_FILE

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine
{

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE("WavAudioFormat 7 hrs")
    {
        using namespace std::literals;
        auto numChannels = 2;
        auto duration = TimeDuration (7h);
        auto sampleRate = 44100.0;
        auto numSamples = toSamples (duration, sampleRate);

        auto headerSizeBytes = static_cast<size_t> (5'888);
        auto totalSizeBytes = headerSizeBytes + static_cast<size_t> (numChannels * numSamples) * sizeof (int16_t);
        auto mb = juce::MemoryBlock (totalSizeBytes);
        auto os = std::unique_ptr<juce::OutputStream> (std::make_unique<juce::MemoryOutputStream> (mb, false));
        auto w = juce::WavAudioFormat().createWriterFor (os,
                                                         juce::AudioFormatWriterOptions().withSampleRate (sampleRate)
                                                                                         .withNumChannels (numChannels));
        auto blockSize = 2048 * 4;
        juce::AudioBuffer<float> temp (numChannels, blockSize);
        temp.clear();

        for (int64_t i = 0; i < numSamples;)
        {
            auto numLeft = numSamples - i;
            auto numThisTime = std::min (static_cast<int64_t> (blockSize), numLeft);

            temp.setSize (numChannels, static_cast<int> (numThisTime), true, false, true);
            w->writeFromAudioSampleBuffer (temp, 0, temp.getNumSamples());

            i += numThisTime;
        }

        w.reset();
        auto is = std::make_unique<juce::MemoryInputStream> (mb, false);
        auto reader = std::unique_ptr<juce::AudioFormatReader> (juce::WavAudioFormat().createReaderFor (is.release(), true));
        CHECK_EQ(reader->lengthInSamples, numSamples);
        CHECK_EQ(reader->numChannels, numChannels);
        CHECK_EQ(reader->sampleRate, sampleRate);
        CHECK_EQ(reader->usesFloatingPointData, false);
        CHECK_EQ(reader->bitsPerSample, 16);
    }
    TEST_CASE("AudioFileInfo channel layout round-trip")
    {
        auto& engine = *Engine::getEngines().getFirst();

        juce::WavAudioFormat format;
        juce::TemporaryFile tempFile (format.getFileExtensions()[0]);

        AudioFile audioFile (engine, tempFile.getFile());
        auto channelLayout = juce::AudioChannelSet::create5point1();
        auto numChannels = channelLayout.size();
        auto sampleRate = 44100.0;
        auto bitDepth = 16;

        // Write a short multi-channel WAV with 5.1 layout
        {
            AudioFileWriter writer (audioFile, &format, numChannels, sampleRate, bitDepth, {}, 0, channelLayout);
            REQUIRE(writer.isOpen());

            juce::AudioBuffer<float> buffer (numChannels, 512);
            buffer.clear();
            writer.appendBuffer (buffer, buffer.getNumSamples());
        }

        // Read back and check the channel layout is preserved
        {
            auto info = audioFile.getInfo();
            CHECK_EQ(info.numChannels, numChannels);
            CHECK_EQ(info.channelLayout, channelLayout);
        }
    }

    TEST_CASE("AudioFileInfo discrete channel layout")
    {
        auto& engine = *Engine::getEngines().getFirst();

        juce::WavAudioFormat format;
        juce::TemporaryFile tempFile (format.getFileExtensions()[0]);

        AudioFile audioFile (engine, tempFile.getFile());
        auto numChannels = 4;
        auto sampleRate = 48000.0;
        auto bitDepth = 24;

        // Write a 4-channel WAV with no specific layout (discrete)
        {
            AudioFileWriter writer (audioFile, &format, numChannels, sampleRate, bitDepth, {}, 0);
            REQUIRE(writer.isOpen());

            juce::AudioBuffer<float> buffer (numChannels, 512);
            buffer.clear();
            writer.appendBuffer (buffer, buffer.getNumSamples());
        }

        // Read back — should get discrete channels (or default mapping)
        {
            auto info = audioFile.getInfo();
            CHECK_EQ(info.numChannels, numChannels);
            // Without explicit layout, WAV reader returns discreteChannels or a default set
            auto isDiscrete = info.channelLayout == juce::AudioChannelSet::discreteChannels (numChannels);
            auto isCanonical = info.channelLayout == juce::AudioChannelSet::canonicalChannelSet (numChannels);
            CHECK((isDiscrete || isCanonical));
        }
    }

    TEST_CASE("AudioFileInfo channel layout write round-trip")
    {
        auto& engine = *Engine::getEngines().getFirst();

        juce::WavAudioFormat format;
        juce::TemporaryFile srcTempFile (format.getFileExtensions()[0]);
        juce::TemporaryFile dstTempFile (format.getFileExtensions()[0]);

        AudioFile srcAudioFile (engine, srcTempFile.getFile());
        AudioFile dstAudioFile (engine, dstTempFile.getFile());
        auto channelLayout = juce::AudioChannelSet::create5point1();
        auto numChannels = channelLayout.size();
        auto sampleRate = 44100.0;
        auto bitDepth = 16;
        auto numSamples = 512;

        // Step 1: Write a 5.1 WAV file
        {
            AudioFileWriter writer (srcAudioFile, &format, numChannels, sampleRate, bitDepth, {}, 0, channelLayout);
            REQUIRE(writer.isOpen());

            juce::AudioBuffer<float> buffer (numChannels, numSamples);
            buffer.clear();
            writer.appendBuffer (buffer, buffer.getNumSamples());
        }

        // Step 2: Read back via AudioFileInfo, then use that info to write a second file
        {
            auto info = srcAudioFile.getInfo();
            REQUIRE(info.channelLayout == channelLayout);

            AudioFileWriter writer (dstAudioFile, &format, info.numChannels,
                                    info.sampleRate, info.bitsPerSample,
                                    info.metadata, 0, info.channelLayout);
            REQUIRE(writer.isOpen());

            // Copy audio data through
            auto reader = std::unique_ptr<juce::AudioFormatReader> (
                AudioFileUtils::createReaderFor (engine, srcAudioFile.getFile()));
            REQUIRE(reader != nullptr);
            writer.writeFromAudioReader (*reader, 0, reader->lengthInSamples);
        }

        // Step 3: Read the second file and verify the layout survived
        {
            auto info = dstAudioFile.getInfo();
            CHECK_EQ(info.numChannels, numChannels);
            CHECK_EQ(info.channelLayout, channelLayout);
            CHECK_EQ(info.lengthInSamples, static_cast<SampleCount> (numSamples));
        }
    }
}


TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("AudioFileInfo update after writing")
    {
        // Create a file
        // Get the info
        // Write to it
        // Get info again
        // Check length and sample rate

        auto& engine = *Engine::getEngines().getFirst();

        juce::WavAudioFormat format;
        juce::TemporaryFile tempFile (format.getFileExtensions()[0]);

        AudioFile audioFile (engine, tempFile.getFile());
        const int numChannels = 2;
        const double sampleRate = 44100.0;
        const int bitDepth = 16;

        // Check file is invalid
        {
            auto info = audioFile.getInfo();
            CHECK_EQ (info.sampleRate, 0.0);
            CHECK_EQ (info.lengthInSamples, static_cast<SampleCount> (0));
            CHECK_EQ (info.getLengthInSeconds(), 0.0);
        }

        // Write 1s silence
        {
            const auto numSamplesToWrite = static_cast<int> (sampleRate);

            AudioFileWriter writer (audioFile, &format, numChannels, sampleRate, bitDepth, {}, 0);
            CHECK (writer.isOpen());

            if (writer.isOpen())
            {
                juce::AudioBuffer<float> buffer (numChannels, numSamplesToWrite);
                buffer.clear();
                writer.appendBuffer (buffer, buffer.getNumSamples());
            }
        }

        // Check file is now valid
        {
            auto info = audioFile.getInfo();
            CHECK_EQ (info.sampleRate, sampleRate);
            CHECK_EQ (info.lengthInSamples, static_cast<SampleCount> (sampleRate));
            CHECK_EQ (info.getLengthInSeconds(), 1.0);
        }
    }

    TEST_CASE ("Memory buffer reader: reads outside the buffer are silent")
    {
        auto& engine = *Engine::getEngines().getFirst();
        auto& afm = engine.getAudioFileManager();

        // 100 frames of 1.0 in 2 channels
        choc::buffer::InterleavedBuffer<float> source (2, 100);
        choc::buffer::setAllFrames (source, [] { return 1.0f; });

        const auto key = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("memory_buffer_reader_test.wav").getFullPathName().toStdString();
        afm.registerMemoryBuffer (key, source.getView(), 44100.0);

        auto reader = afm.createMemoryReader (AudioFile (engine, juce::File (key)));
        REQUIRE (reader);

        auto read = [&reader] (juce::int64 start, int numSamples)
        {
            juce::AudioBuffer<float> dest (2, numSamples);
            dest.clear();
            CHECK (reader->read (dest.getArrayOfWritePointers(), 2, start, numSamples));

            std::vector<float> samples;

            for (int i = 0; i < numSamples; ++i)
                samples.push_back (dest.getSample (1, i));

            return samples;
        };

        // Inside, and across the end
        CHECK (read (10, 4) == std::vector<float> { 1.0f, 1.0f, 1.0f, 1.0f });
        CHECK (read (98, 4) == std::vector<float> { 1.0f, 1.0f, 0.0f, 0.0f });

        // Entirely past the end, as a one-shot clip's offset reaching the end of its file
        CHECK (read (100, 4) == std::vector<float> { 0.0f, 0.0f, 0.0f, 0.0f });
        CHECK (read (150, 4) == std::vector<float> { 0.0f, 0.0f, 0.0f, 0.0f });

        // Before the start
        CHECK (read (-2, 4) == std::vector<float> { 0.0f, 0.0f, 1.0f, 1.0f });
        CHECK (read (-10, 4) == std::vector<float> { 0.0f, 0.0f, 0.0f, 0.0f });

        // Null destination channels are skipped, as AudioFileCache passes for unused channels
        {
            std::vector<float> right (4, -1.0f);
            float* chans[] = { nullptr, right.data() };
            CHECK (reader->read (chans, 2, 98, 4));
            CHECK (right == std::vector<float> { 1.0f, 1.0f, 0.0f, 0.0f });
        }

        afm.unregisterMemoryBuffer (key);
    }

    // Fills each channel with something different, so mixed up channels or sample types show up
    static juce::AudioBuffer<float> createTestSignal (int numChannels, int numSamples)
    {
        juce::AudioBuffer<float> buffer (numChannels, numSamples);

        for (int channel = 0; channel < numChannels; ++channel)
            for (int i = 0; i < numSamples; ++i)
                buffer.setSample (channel, i, (channel == 0 ? 0.5f : -0.25f) * std::sin (0.01f * (float) (channel + 1) * (float) i));

        return buffer;
    }

    static float getMaxDifference (const juce::AudioBuffer<float>& expected, juce::int64 expectedStart,
                                   const juce::AudioBuffer<float>& actual)
    {
        float maxDifference = 0.0f;

        for (int channel = 0; channel < actual.getNumChannels(); ++channel)
        {
            for (int i = 0; i < actual.getNumSamples(); ++i)
            {
                const auto pos = expectedStart + i;
                const auto e = pos < expected.getNumSamples() ? expected.getSample (channel, (int) pos) : 0.0f;
                maxDifference = std::max (maxDifference, std::abs (e - actual.getSample (channel, i)));
            }
        }

        return maxDifference;
    }

    TEST_CASE ("Audio files are read the same by every type of reader")
    {
        auto& engine = *Engine::getEngines().getFirst();
        auto& formats = engine.getAudioFileFormatManager();
        constexpr int numChannels = 2, numSamples = 70'000, blockSize = 1'000;
        const auto signal = createTestSignal (numChannels, numSamples);

        struct TestFormat { juce::AudioFormat* format; int bitDepth; float tolerance; };

        for (auto [format, bitDepth, tolerance] : { TestFormat { formats.getWavFormat(),          16, 1.0e-4f },
                                                    TestFormat { formats.getWavFormat(),          24, 1.0e-6f },
                                                    TestFormat { formats.getWavFormat(),          32, 0.0f },
                                                    TestFormat { formats.getAiffFormat(),         16, 1.0e-4f },
                                                    TestFormat { formats.getAiffFormat(),         24, 1.0e-6f },
                                                    TestFormat { formats.getFlacFormat(),         24, 1.0e-6f },
                                                    TestFormat { formats.getOggFormat(),          16, 0.05f },
                                                    // The writer's JUCE_UNDENORMALISE rounds samples slightly on Intel
                                                    TestFormat { formats.getFrozenFileFormat(),   32, 1.0e-7f } })
        {
            CAPTURE (format->getFormatName().toStdString());
            CAPTURE (bitDepth);

            juce::TemporaryFile tempFile (format->getFileExtensions()[0]);
            const AudioFile audioFile (engine, tempFile.getFile());

            {
                AudioFileWriter writer (audioFile, format, numChannels, 44100.0, bitDepth, {}, 0);
                REQUIRE (writer.isOpen());
                auto buffer = signal;
                REQUIRE (writer.appendBuffer (buffer, numSamples));
            }

            auto createReader = [&] { return std::unique_ptr<juce::AudioFormatReader> (AudioFileUtils::createReaderFor (engine, audioFile.getFile())); };
            REQUIRE (createReader());
            CHECK_EQ (createReader()->lengthInSamples, numSamples);

            // Within a block, across the block boundaries the buffering readers use, and across and after the end
            const juce::int64 positions[] = { 0, 123, 32'768 - 500, 65'536 - 500, numSamples - 400, numSamples + 10 };

            auto checkReader = [&] (juce::AudioFormatReader& reader)
            {
                for (auto position : positions)
                {
                    CAPTURE (position);

                    juce::AudioBuffer<float> floats (numChannels, blockSize);
                    CHECK (reader.read (&floats, 0, blockSize, position, true, true));
                    CHECK_LE (getMaxDifference (signal, position, floats), tolerance);

                    juce::AudioBuffer<double> doubles (numChannels, blockSize);
                    CHECK (reader.read (&doubles, 0, blockSize, position, true, true));
                    floats.makeCopyOf (doubles);
                    CHECK_LE (getMaxDifference (signal, position, floats), tolerance);
                }
            };

            juce::TimeSliceThread thread ("reader test");
            thread.startThread();

            SUBCASE ("Format's reader")
            {
                checkReader (*createReader());
            }

            SUBCASE ("MemoryMappedFileReader")
            {
                if (auto mapped = AudioFileUtils::createMappedFileAndReaderFor (engine, audioFile.getFile()))
                {
                    MemoryMappedFileReader reader (std::move (mapped));
                    checkReader (reader);
                }
            }

            SUBCASE ("BufferingAudioReaderWrapper")
            {
                BufferingAudioReaderWrapper reader (std::make_unique<juce::BufferingAudioReader> (createReader().release(), thread, 48'000));
                reader.setReadTimeout (-1);
                checkReader (reader);
            }

            SUBCASE ("BufferedFileReader")
            {
                BufferedFileReader reader (createReader().release(), thread, -1);
                reader.setReadTimeout (-1);
                checkReader (reader);
            }

            SUBCASE ("BufferedAudioReader")
            {
                auto source = std::make_shared<BufferedAudioReader> (createReader(), thread);
                thread.addTimeSliceClient (source.get());

                // Reads fail until that part of the file has been loaded
                for (juce::AudioBuffer<float> lastSample (numChannels, 1); ! source->read (&lastSample, 0, 1, numSamples - 1, true, true);)
                    juce::Thread::sleep (1);

                // The source reader is deleted once the file's loaded, so this mustn't use it
                CHECK_EQ (source->getProportionComplete(), 1.0f);

                checkReader (*source);

                BufferedFileReaderWrapper wrapper (source);
                checkReader (wrapper);
            }

            SUBCASE ("AudioFileCache")
            {
                auto reader = engine.getAudioFileManager().cache.createReader (audioFile);
                REQUIRE (reader != nullptr);

                const auto channels = ChannelConfiguration::stereo();

                for (auto position : positions)
                {
                    CAPTURE (position);

                    // Reading at an offset has to leave the samples before it alone
                    constexpr int offset = 100;
                    juce::AudioBuffer<float> dest (numChannels, offset + blockSize);

                    for (int channel = 0; channel < numChannels; ++channel)
                        juce::FloatVectorOperations::fill (dest.getWritePointer (channel), 2.0f, dest.getNumSamples());

                    reader->setReadPosition (position);
                    CHECK (reader->readSamples (blockSize, dest, channels, offset, channels, 5000));
                    CHECK_EQ (dest.findMinMax (0, 0, offset), juce::Range<float> (2.0f, 2.0f));

                    juce::AudioBuffer<float> block (dest.getArrayOfWritePointers(), numChannels, offset, blockSize);
                    CHECK_LE (getMaxDifference (signal, position, block), tolerance);
                }
            }
        }
    }

    TEST_CASE ("AudioFileWriter: native samples are written in the writer's sample type")
    {
        auto& engine = *Engine::getEngines().getFirst();
        auto format = engine.getAudioFileFormatManager().getWavFormat();
        constexpr int numSamples = 5'000;
        auto signal = createTestSignal (2, numSamples);

        for (int bitDepth : { 16, 24, 32 })
        {
            CAPTURE (bitDepth);

            juce::TemporaryFile tempFile (".wav"), reversedFile (".wav");
            const AudioFile audioFile (engine, tempFile.getFile());

            {
                // A third channel with no data, as the array is null-terminated
                AudioFileWriter writer (audioFile, format, 3, 44100.0, bitDepth, {}, 0);
                REQUIRE (writer.isOpen());

                juce::AudioBuffer<float> nativeSamples (signal);

                if (bitDepth < 32)
                    for (int channel = 0; channel < 2; ++channel)
                        for (int i = 0; i < numSamples; ++i)
                            reinterpret_cast<int*> (nativeSamples.getWritePointer (channel))[i] = juce::roundToInt (signal.getSample (channel, i) * (double) 0x7fffffff);

                const int* channels[] = { reinterpret_cast<const int*> (nativeSamples.getReadPointer (0)),
                                          reinterpret_cast<const int*> (nativeSamples.getReadPointer (1)), nullptr };
                CHECK (writer.appendBuffer (channels, numSamples));
            }

            auto expected = signal;
            expected.setSize (3, numSamples, true, true);
            const auto tolerance = bitDepth == 16 ? 1.0e-4f : 1.0e-6f;

            auto checkFile = [&] (const juce::File& file)
            {
                std::unique_ptr<juce::AudioFormatReader> reader (AudioFileUtils::createReaderFor (engine, file));
                REQUIRE (reader);
                REQUIRE_EQ (reader->lengthInSamples, numSamples);

                juce::AudioBuffer<float> dest (3, numSamples);
                CHECK (reader->read (&dest, 0, numSamples, 0, true, true));
                CHECK_LE (getMaxDifference (expected, 0, dest), tolerance);
            };

            checkFile (audioFile.getFile());

            // This reads and writes native samples
            std::atomic<float> progress { 0.0f };
            CHECK (AudioFileUtils::reverse (engine, audioFile.getFile(), reversedFile.getFile(), progress, nullptr));
            expected.reverse (0, numSamples);
            checkFile (reversedFile.getFile());
        }
    }
}

} // namespace tracktion::inline engine

#endif
