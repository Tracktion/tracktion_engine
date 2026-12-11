/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && GRAPH_UNIT_TESTS_LOCKFREENODEPLAYER

#include "../../3rd_party/doctest/tracktion_doctest.hpp"

namespace tracktion::inline graph {

TEST_SUITE ("tracktion_graph")
{
    TEST_CASE ("LockFreeMultiThreadedNodePlayer: concurrent graph swap stress")
    {
        // Repeatedly posts new graphs from a non-real-time thread whilst blocks
        // are being processed and pool threads are running. This stresses the
        // PreparedNode hand-over between the pushing thread, the audio thread
        // and the free-running pool threads, which has previously caused data
        // races where a pool thread could read a PreparedNode whilst it was
        // being swapped or destroyed. Run under TSan/ASan to catch regressions
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 64;
        constexpr int numBlocksToProcess = 2000;

        auto makeGraph = [] (int numSources)
        {
            std::vector<std::unique_ptr<Node>> nodes;

            for (int i = 0; i < numSources; ++i)
                nodes.push_back (std::make_unique<SinNode> (220.0f * (float) (i + 1)));

            return std::make_unique<BasicSummingNode> (std::move (nodes));
        };

        for (auto strategy : { ThreadPoolStrategy::realTime,
                               ThreadPoolStrategy::lightweightSemHybrid,
                               ThreadPoolStrategy::lightweightSemaphoreWakeQueued })
        {
            LockFreeMultiThreadedNodePlayer player { getPoolCreatorFunction (strategy) };
            player.setNumThreads (4);
            player.setNode (makeGraph (4), sampleRate, blockSize);

            std::atomic<bool> shouldStopPushing { false };
            std::atomic<int> numGraphsPushed { 0 };

            std::thread pushingThread ([&]
            {
                for (int i = 0; ! shouldStopPushing; ++i)
                {
                    player.setNode (makeGraph (2 + (i % 6)), sampleRate, blockSize);
                    ++numGraphsPushed;

                    if ((i % 8) == 0)
                        std::this_thread::yield();
                }
            });

            choc::buffer::ChannelArrayBuffer<float> audioBuffer;
            audioBuffer.resize ({ (choc::buffer::ChannelCount) 1, (choc::buffer::FrameCount) blockSize });
            tracktion_engine::MidiMessageArray midi;
            int64_t numSamplesDone = 0;

            auto processBlock = [&]
            {
                audioBuffer.clear();
                midi.clear();
                const auto referenceSampleRange = juce::Range<int64_t>::withStartAndLength (numSamplesDone, blockSize);
                player.process ({ (choc::buffer::FrameCount) blockSize, referenceSampleRange, { audioBuffer.getView(), midi } });
                numSamplesDone += blockSize;
            };

            for (int block = 0; block < numBlocksToProcess; ++block)
            {
                processBlock();

                // Give the pushing thread a chance to get in between blocks
                if ((block % 16) == 0)
                    std::this_thread::yield();
            }

            shouldStopPushing = true;
            pushingThread.join();

            CHECK (numGraphsPushed.load() > 0);

            // Check the player still produces output after all the swapping
            player.setNode (makeGraph (4), sampleRate, blockSize);

            float maxMagnitude = 0.0f;

            for (int block = 0; block < 10; ++block)
            {
                processBlock();
                auto juceBuffer = toAudioBuffer (audioBuffer.getView());
                maxMagnitude = std::max (maxMagnitude, juceBuffer.getMagnitude (0, 0, juceBuffer.getNumSamples()));
            }

            CHECK (maxMagnitude > 0.0f);

            player.clearNode();
        }
    }

    TEST_CASE ("LockFreeMultiThreadedNodePlayer: threads with no Nodes to process come back to the block")
    {
        // One slow Node feeds several chains, so the pool threads have nothing
        // to do for most of each block and the chains are only queued once the
        // slow Node has finished. There is a gap between blocks as well, so
        // strategies that put threads to sleep have to wake them at the start
        // of a block and when the chains are queued during it. The number of
        // threads is changed part way through as that recreates them
        using namespace std::chrono_literals;
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 64;
        constexpr int numBlocksToProcess = 150;
        constexpr int numChains = 8;

        for (auto strategy : test_utilities::getThreadPoolStrategies())
        {
            CAPTURE (test_utilities::getName (strategy).toStdString());

            auto slowNode = std::make_shared<FunctionNode> (makeNode<SinNode> (220.0f),
                                                            [numSamples = 0] (float s) mutable
                                                            {
                                                                if ((numSamples++ % blockSize) == 0)
                                                                    std::this_thread::sleep_for (200us);

                                                                return s;
                                                            });
            std::vector<std::unique_ptr<Node>> chains;

            for (int i = 0; i < numChains; ++i)
                chains.push_back (makeGainNode (makeNode<ForwardingNode> (slowNode), 1.0f / numChains));

            LockFreeMultiThreadedNodePlayer player { getPoolCreatorFunction (strategy) };
            player.setNumThreads (4);
            player.setNode (std::make_unique<BasicSummingNode> (std::move (chains)), sampleRate, blockSize);

            choc::buffer::ChannelArrayBuffer<float> audioBuffer;
            audioBuffer.resize ({ (choc::buffer::ChannelCount) 1, (choc::buffer::FrameCount) blockSize });
            tracktion_engine::MidiMessageArray midi;
            juce::AudioBuffer<float> output (1, numBlocksToProcess * blockSize);
            int64_t numSamplesDone = 0;

            for (int block = 0; block < numBlocksToProcess; ++block)
            {
                if (block == numBlocksToProcess / 3)
                    player.setNumThreads (2);
                else if (block == 2 * numBlocksToProcess / 3)
                    player.setNumThreads (4);

                audioBuffer.clear();
                midi.clear();
                const auto referenceSampleRange = juce::Range<int64_t>::withStartAndLength (numSamplesDone, blockSize);
                player.process ({ (choc::buffer::FrameCount) blockSize, referenceSampleRange, { audioBuffer.getView(), midi } });

                output.copyFrom (0, (int) numSamplesDone, toAudioBuffer (audioBuffer.getView()), 0, 0, blockSize);
                numSamplesDone += blockSize;

                std::this_thread::sleep_for (200us);
            }

            // The chains sum back to the sin wave if they were all processed in every block
            CHECK (output.getMagnitude (0, 0, output.getNumSamples()) == doctest::Approx (1.0f).epsilon (0.01));
            CHECK (output.getRMSLevel (0, 0, output.getNumSamples()) == doctest::Approx (0.707f).epsilon (0.01));

            player.clearNode();
        }
    }

    TEST_CASE ("LockFreeMultiThreadedNodePlayer: setNode doesn't drop blocks")
    {
        // Posting a new graph with an unchanged number of threads mustn't stop
        // process() from running, so a constant level graph should produce that
        // level in every block whilst another thread keeps calling setNode
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 64;
        constexpr int numBlocksToProcess = 4000;
        constexpr int minNumGraphsToPush = 10;
        constexpr int numSources = 4;
        constexpr float expectedLevel = 0.5f;

        auto makeGraph = []
        {
            std::vector<std::unique_ptr<Node>> nodes;

            for (int i = 0; i < numSources; ++i)
                nodes.push_back (makeNode<FunctionNode> (makeNode<SilentNode> (1),
                                                         [] (float) { return expectedLevel / numSources; }));

            return std::make_unique<BasicSummingNode> (std::move (nodes));
        };

        for (size_t numThreads : { (size_t) 0, (size_t) 2 })
        {
            for (auto strategy : test_utilities::getThreadPoolStrategies())
            {
                CAPTURE (numThreads);
                CAPTURE (test_utilities::getName (strategy).toStdString());

                LockFreeMultiThreadedNodePlayer player { getPoolCreatorFunction (strategy) };
                player.setNumThreads (numThreads);
                player.setNode (makeGraph(), sampleRate, blockSize);

                std::atomic<bool> shouldStopPushing { false };
                std::atomic<int> numGraphsPushed { 0 };

                std::thread pushingThread ([&]
                {
                    while (! shouldStopPushing)
                    {
                        player.setNode (makeGraph(), sampleRate, blockSize);
                        ++numGraphsPushed;
                    }
                });

                choc::buffer::ChannelArrayBuffer<float> audioBuffer;
                audioBuffer.resize ({ (choc::buffer::ChannelCount) 1, (choc::buffer::FrameCount) blockSize });
                tracktion_engine::MidiMessageArray midi;
                int64_t numSamplesDone = 0;
                int numBadBlocks = 0;

                // The pushing thread can take longer to start than the blocks take to process,
                // so carry on until it has pushed some graphs for them to be swapped in
                for (int block = 0; block < numBlocksToProcess || numGraphsPushed < minNumGraphsToPush; ++block)
                {
                    audioBuffer.clear();
                    midi.clear();
                    const auto referenceSampleRange = juce::Range<int64_t>::withStartAndLength (numSamplesDone, blockSize);
                    player.process ({ (choc::buffer::FrameCount) blockSize, referenceSampleRange, { audioBuffer.getView(), midi } });
                    numSamplesDone += blockSize;

                    auto juceBuffer = toAudioBuffer (audioBuffer.getView());
                    const auto range = juce::FloatVectorOperations::findMinAndMax (juceBuffer.getReadPointer (0), blockSize);

                    if (std::abs (range.getStart() - expectedLevel) > 0.001f
                        || std::abs (range.getEnd() - expectedLevel) > 0.001f)
                        ++numBadBlocks;
                }

                shouldStopPushing = true;
                pushingThread.join();

                CHECK (numGraphsPushed.load() >= minNumGraphsToPush);
                CHECK (numBadBlocks == 0);

                player.clearNode();
            }
        }
    }

    TEST_CASE ("LockFreeObject: tryTakeRetiredNonRealTime")
    {
        LockFreeObject<int> object;
        auto canAlwaysRelease = [] (const int*) { return true; };

        // Nothing pushed or retired
        CHECK (object.tryTakeRetiredNonRealTime (canAlwaysRelease) == nullptr);
        CHECK (! object.hasPendingOrRetiredNonRealTime());

        // A pending object that hasn't been swapped in is never taken
        CHECK (object.pushNonRealTime (1) == nullptr);
        CHECK (object.hasPendingOrRetiredNonRealTime());
        CHECK (object.tryTakeRetiredNonRealTime (canAlwaysRelease) == nullptr);

        // Swapping the first object in leaves nothing retired
        {
            auto access = object.getScopedAccess();
            REQUIRE (access.get() != nullptr);
            CHECK (*access.get() == 1);
        }

        CHECK (! object.hasPendingOrRetiredNonRealTime());

        // Swapping a second object in retires the first
        CHECK (object.pushNonRealTime (2) == nullptr);
        CHECK (object.tryTakeRetiredNonRealTime (canAlwaysRelease) == nullptr);

        {
            auto access = object.getScopedAccess();
            REQUIRE (access.get() != nullptr);
            CHECK (*access.get() == 2);
        }

        CHECK (object.hasPendingOrRetiredNonRealTime());

        // canRelease rejecting it leaves it retired
        CHECK (object.tryTakeRetiredNonRealTime ([] (const int*) { return false; }) == nullptr);
        CHECK (object.hasPendingOrRetiredNonRealTime());

        // canRelease is passed the retired object
        auto retired = object.tryTakeRetiredNonRealTime ([] (const int* o) { return o != nullptr && *o == 1; });
        REQUIRE (retired != nullptr);
        CHECK (*retired == 1);
        CHECK (! object.hasPendingOrRetiredNonRealTime());

        // The current object is untouched
        {
            auto access = object.getScopedAccess();
            REQUIRE (access.get() != nullptr);
            CHECK (*access.get() == 2);
        }

        // The real-time thread having access means nothing can be taken
        CHECK (object.pushNonRealTime (3) == nullptr);

        {
            auto access = object.getScopedAccess();
            CHECK (object.tryTakeRetiredNonRealTime (canAlwaysRelease) == nullptr);
            CHECK (object.hasPendingOrRetiredNonRealTime());
        }

        CHECK (object.tryTakeRetiredNonRealTime (canAlwaysRelease) != nullptr);
        object.clear();
    }

    TEST_CASE ("LockFreeMultiThreadedNodePlayer: freeRetiredGraph frees the previous graph")
    {
        // Once the audio thread has swapped a new graph in, the previous one
        // should be freed by freeRetiredGraph without another graph being set
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 64;

        auto makeGraph = [] (std::shared_ptr<int> sentinel)
        {
            std::vector<std::unique_ptr<Node>> nodes;

            for (int i = 0; i < 4; ++i)
                nodes.push_back (makeNode<FunctionNode> (makeNode<SinNode> (220.0f * (float) (i + 1)),
                                                         [sentinel] (float s) { return s; }));

            return std::make_unique<BasicSummingNode> (std::move (nodes));
        };

        for (size_t numThreads : { (size_t) 0, (size_t) 2 })
        {
            for (auto strategy : test_utilities::getThreadPoolStrategies())
            {
                CAPTURE (numThreads);
                CAPTURE (test_utilities::getName (strategy).toStdString());

                LockFreeMultiThreadedNodePlayer player { getPoolCreatorFunction (strategy) };
                player.setNumThreads (numThreads);

                choc::buffer::ChannelArrayBuffer<float> audioBuffer;
                audioBuffer.resize ({ (choc::buffer::ChannelCount) 1, (choc::buffer::FrameCount) blockSize });
                tracktion_engine::MidiMessageArray midi;
                int64_t numSamplesDone = 0;

                auto processBlocks = [&] (int numBlocks)
                {
                    for (int block = 0; block < numBlocks; ++block)
                    {
                        audioBuffer.clear();
                        midi.clear();
                        const auto referenceSampleRange = juce::Range<int64_t>::withStartAndLength (numSamplesDone, blockSize);
                        player.process ({ (choc::buffer::FrameCount) blockSize, referenceSampleRange, { audioBuffer.getView(), midi } });
                        numSamplesDone += blockSize;
                    }
                };

                auto firstSentinel = std::make_shared<int> (1);
                std::weak_ptr<int> firstGraphAlive = firstSentinel;
                player.setNode (makeGraph (std::move (firstSentinel)), sampleRate, blockSize);
                processBlocks (4);

                // Nothing has been retired yet
                CHECK (player.freeRetiredGraph());
                CHECK (! firstGraphAlive.expired());

                auto secondSentinel = std::make_shared<int> (2);
                std::weak_ptr<int> secondGraphAlive = secondSentinel;
                player.setNode (makeGraph (std::move (secondSentinel)), sampleRate, blockSize);

                // The second graph is pending so it mustn't be taken, and the first is still in use
                CHECK (! player.freeRetiredGraph());
                CHECK (! firstGraphAlive.expired());
                CHECK (! secondGraphAlive.expired());

                // The second graph is swapped in, retiring the first, which isn't
                // freed however many blocks are processed
                processBlocks (100);
                CHECK (! firstGraphAlive.expired());

                // freeRetiredGraph never waits, so it might need a few attempts
                // whilst pool threads finish with the first graph
                bool nothingLeft = false;

                for (int attempt = 0; attempt < 1000 && ! nothingLeft; ++attempt)
                {
                    nothingLeft = player.freeRetiredGraph();

                    if (! nothingLeft)
                        std::this_thread::yield();
                }

                CHECK (nothingLeft);
                CHECK (firstGraphAlive.expired());
                CHECK (! secondGraphAlive.expired());

                // The second graph still plays
                processBlocks (1);
                auto juceBuffer = toAudioBuffer (audioBuffer.getView());
                CHECK (juceBuffer.getMagnitude (0, 0, juceBuffer.getNumSamples()) > 0.0f);

                player.clearNode();
                CHECK (secondGraphAlive.expired());
            }
        }
    }

    TEST_CASE ("LockFreeMultiThreadedNodePlayer: freeRetiredGraph stress")
    {
        // Sets graphs and frees retired ones from one thread whilst blocks are
        // processed on another, with pool threads running. Run under TSan/ASan
        // to catch regressions
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 64;
        constexpr int numBlocksToProcess = 2000;

        auto makeGraph = [] (int numSources)
        {
            std::vector<std::unique_ptr<Node>> nodes;

            for (int i = 0; i < numSources; ++i)
                nodes.push_back (std::make_unique<SinNode> (220.0f * (float) (i + 1)));

            return std::make_unique<BasicSummingNode> (std::move (nodes));
        };

        for (auto strategy : test_utilities::getThreadPoolStrategies())
        {
            CAPTURE (test_utilities::getName (strategy).toStdString());

            LockFreeMultiThreadedNodePlayer player { getPoolCreatorFunction (strategy) };
            player.setNumThreads (4);
            player.setNode (makeGraph (4), sampleRate, blockSize);

            std::atomic<bool> shouldStopPushing { false };
            std::atomic<int> numGraphsPushed { 0 };

            std::thread pushingThread ([&]
            {
                for (int i = 0; ! shouldStopPushing; ++i)
                {
                    if ((i % 4) == 0)
                    {
                        player.setNode (makeGraph (2 + (i % 6)), sampleRate, blockSize);
                        ++numGraphsPushed;
                    }

                    [[maybe_unused]] const bool nothingLeft = player.freeRetiredGraph();
                    std::this_thread::yield();
                }
            });

            choc::buffer::ChannelArrayBuffer<float> audioBuffer;
            audioBuffer.resize ({ (choc::buffer::ChannelCount) 1, (choc::buffer::FrameCount) blockSize });
            tracktion_engine::MidiMessageArray midi;
            int64_t numSamplesDone = 0;

            auto processBlock = [&]
            {
                audioBuffer.clear();
                midi.clear();
                const auto referenceSampleRange = juce::Range<int64_t>::withStartAndLength (numSamplesDone, blockSize);
                player.process ({ (choc::buffer::FrameCount) blockSize, referenceSampleRange, { audioBuffer.getView(), midi } });
                numSamplesDone += blockSize;
            };

            for (int block = 0; block < numBlocksToProcess; ++block)
            {
                processBlock();

                if ((block % 16) == 0)
                    std::this_thread::yield();
            }

            shouldStopPushing = true;
            pushingThread.join();

            CHECK (numGraphsPushed.load() > 0);

            // Once the last graph has been swapped in, everything else should be freed
            processBlock();
            bool nothingLeft = false;

            for (int attempt = 0; attempt < 1000 && ! nothingLeft; ++attempt)
            {
                nothingLeft = player.freeRetiredGraph();

                if (! nothingLeft)
                    std::this_thread::yield();
            }

            CHECK (nothingLeft);

            player.clearNode();
        }
    }
}

} // namespace tracktion::inline graph

#endif
