/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#pragma once


#if TRACKTION_UNIT_TESTS && GRAPH_UNIT_TESTS_PLAYHEAD

#include "../../3rd_party/doctest/tracktion_doctest.hpp"

namespace tracktion::inline graph {

TEST_SUITE ("tracktion_graph")
{
    TEST_CASE ("PlayHead")
    {
        // SplitTimelineRange
        {
            PlayHead playHead;
            playHead.play ({ 0, 1000 }, true);

            {
                const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { 250, 750 });
                CHECK (! tr.isSplit);
                CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 250);
                CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 750);
                CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 0);
            }

            {
                const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { 750, 1250 });
                CHECK (tr.isSplit);
                CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 750);
                CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 1000);
                CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 250);
            }

            {
                playHead.play ({ 0, 1500 }, false);
                const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { 500, 1500 });
                CHECK (! tr.isSplit);
                CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 500);
                CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 1500);
                CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 0);
            }
        }

        // PlayHead playing
        {
            {
                PlayHead playHead;
                playHead.play ({ 0, 10'000 }, false);
                juce::Range<int64_t> referenceRange;

                CHECK_EQ (playHead.getPosition(), (int64_t) 0);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) 0);

                referenceRange += 500;
                playHead.setReferenceSampleRange (referenceRange);
                CHECK_EQ (playHead.getPosition(), (int64_t) 500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) 0);

                referenceRange += 1000;
                playHead.setReferenceSampleRange (referenceRange);
                CHECK_EQ (playHead.getPosition(), (int64_t) 1500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) 0);

                playHead.stop();
                referenceRange += 500;
                playHead.setReferenceSampleRange (referenceRange);
                CHECK_EQ (playHead.getPosition(), (int64_t) 1500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) 1500);

                playHead.play();
                CHECK_EQ (playHead.getPosition(), (int64_t) 1500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) -500);
                CHECK_EQ (playHead.getPosition(), (int64_t) 1500);
                referenceRange += 500;
                playHead.setReferenceSampleRange (referenceRange);
                CHECK_EQ (playHead.getPosition(), (int64_t) 2000);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (0), (int64_t) -500);
            }

            {
                PlayHead playHead;
                playHead.play ({ 0, 2'000 }, true);
                int64_t referencePos = 0;

                auto incrementReferencePos = [&] (int64_t numSamples)
                {
                    referencePos += numSamples;
                    playHead.setReferenceSampleRange ({ referencePos, referencePos });
                };

                CHECK_EQ (playHead.getPosition(), (int64_t) 0);
                incrementReferencePos (1000);
                CHECK_EQ (playHead.getPosition(), (int64_t) 1000);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (referencePos), playHead.getPosition());

                {
                    const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { referencePos, referencePos + 500 });

                    CHECK (! tr.isSplit);
                    CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 1000);
                    CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 1500);
                    CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                    CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 0);
                }

                incrementReferencePos (500);
                CHECK_EQ (playHead.getPosition(), (int64_t) 1500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (referencePos), playHead.getPosition());

                {
                    const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { referencePos, referencePos + 1000 });

                    CHECK (tr.isSplit);
                    CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 1500);
                    CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 2000);
                    CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                    CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 500);
                }
            }

            {
                PlayHead playHead;
                playHead.play ({ 1'000, 3'000 }, true);
                int64_t referencePos = 0;

                auto incrementReferencePos = [&] (int64_t numSamples)
                {
                    referencePos += numSamples;
                    playHead.setReferenceSampleRange ({ referencePos, referencePos });
                };

                CHECK_EQ (playHead.getPosition(), (int64_t) 1'000);
                incrementReferencePos (1'000);
                CHECK_EQ (playHead.getPosition(), (int64_t) 2'000);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (referencePos), playHead.getPosition());

                {
                    const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { referencePos, referencePos + 500 });

                    CHECK (! tr.isSplit);
                    CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 2'000);
                    CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 2'500);
                    CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 0);
                    CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 0);
                }

                incrementReferencePos (500);
                CHECK_EQ (playHead.getPosition(), (int64_t) 2'500);
                CHECK_EQ (playHead.referenceSamplePositionToTimelinePosition (referencePos), playHead.getPosition());

                {
                    const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { referencePos, referencePos + 1'000 });

                    CHECK (tr.isSplit);
                    CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 2'500);
                    CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 3'000);
                    CHECK_EQ (tr.timelineRange2.getStart(), (int64_t) 1'000);
                    CHECK_EQ (tr.timelineRange2.getEnd(), (int64_t) 1'500);
                }
            }

            {
                PlayHead playHead;
                playHead.play ({ 1'000, 3'000 }, true);
                playHead.setRollInToLoop (500);
                CHECK (playHead.isPlaying());
                CHECK (playHead.isLooping());
                CHECK (playHead.isRollingIntoLoop());

                CHECK_EQ (playHead.getPosition(), (int64_t) 500);
                playHead.setReferenceSampleRange ({ 500, 500 });
                CHECK_EQ (playHead.getPosition(), (int64_t) 1'000);
                CHECK (! playHead.isRollingIntoLoop());
            }
        }
    }

    TEST_CASE ("PlayHead: Empty loop range")
    {
        // An empty loop range can't be wrapped into so positions pass through unchanged
        CHECK_EQ (PlayHead::linearPositionToLoopPosition (1'234, {}), (int64_t) 1'234);
        CHECK_EQ (PlayHead::linearPositionToLoopPosition (1'234, { 500, 500 }), (int64_t) 1'234);
        CHECK_EQ (PlayHead::linearPositionToLoopPosition (-1'234, { 500, 500 }), (int64_t) -1'234);

        // Enabling looping with an empty range (e.g. the transport's loop being turned
        // off and back on) mustn't leave the play head looping over nothing
        {
            PlayHead playHead;
            playHead.play ({ 0, 10'000 }, false);
            playHead.setReferenceSampleRange ({ 1'500, 2'000 });
            CHECK_EQ (playHead.getPosition(), (int64_t) 1'500);

            playHead.setLoopRange (true, { 1'000, 2'000 });
            CHECK (playHead.isLooping());
            CHECK_EQ (playHead.getPosition(), (int64_t) 1'500);

            playHead.setLoopRange (false, {});
            CHECK (! playHead.isLooping());
            CHECK_EQ (playHead.getPosition(), (int64_t) 1'500);

            playHead.setLoopRange (true, {});
            CHECK (! playHead.isLooping());
            CHECK_EQ (playHead.getPosition(), (int64_t) 1'500);

            const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { 1'500, 2'000 });
            CHECK (! tr.isSplit);
            CHECK_EQ (tr.timelineRange1.getStart(), (int64_t) 1'500);
            CHECK_EQ (tr.timelineRange1.getEnd(), (int64_t) 2'000);

            playHead.setLoopRange (true, { 1'000, 2'000 });
            CHECK (playHead.isLooping());
            CHECK_EQ (playHead.getPosition(), (int64_t) 1'500);
        }

        // Toggling the loop on and off while another thread reads the position
        // mustn't ever see looping with an empty range
        {
            PlayHead playHead;
            playHead.play ({ 0, 10'000 }, false);
            playHead.setReferenceSampleRange ({ 1'500, 2'000 });

            std::atomic<bool> finished { false };
            std::thread reader ([&]
            {
                int64_t referencePos = 1'500;

                while (! finished.load (std::memory_order_acquire))
                {
                    referencePos += 10;
                    playHead.setReferenceSampleRange ({ referencePos, referencePos + 10 });
                    [[maybe_unused]] const auto tr = referenceSampleRangeToSplitTimelineRange (playHead, { referencePos, referencePos + 10 });
                }
            });

            for (int i = 0; i < 10'000; ++i)
            {
                playHead.setLoopRange (true, { 1'000, 2'000 }, false);
                playHead.setLoopRange (false, {}, false);
            }

            finished.store (true, std::memory_order_release);
            reader.join();
            CHECK (! playHead.isLooping());
        }
    }

    TEST_CASE ("PlayHead: Setting the position while the loop is turned off")
    {
        // The position's clipped to the loop, so turning the loop off from another
        // thread mustn't clip it to the empty range that leaves behind
        PlayHead playHead;
        playHead.play ({ 0, 10'000 }, false);
        playHead.setReferenceSampleRange ({ 1'500, 2'000 });

        std::atomic<bool> finished { false };
        int64_t numWrongPositions = 0;

        std::thread positionSetter ([&]
        {
            while (! finished.load (std::memory_order_acquire))
            {
                playHead.overridePosition (1'500);

                if (playHead.getPlayoutSyncPosition() != 1'500)
                    ++numWrongPositions;
            }
        });

        for (int i = 0; i < 500'000; ++i)
        {
            playHead.setLoopRange (true, { 1'000, 2'000 }, false);
            playHead.setLoopRange (false, {}, false);
        }

        finished.store (true, std::memory_order_release);
        positionSetter.join();
        CHECK_EQ (numWrongPositions, (int64_t) 0);
    }
}

} // namespace tracktion::inline graph

#endif
