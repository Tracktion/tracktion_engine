/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/


#include "tracktion_Tempo.h"
#include "../../3rd_party/choc/choc/text/choc_StringUtilities.h"

#if TRACKTION_UNIT_TESTS && TRACKTION_UNIT_TESTS_TIME

#include "../../3rd_party/doctest/tracktion_doctest.hpp"

namespace tracktion::inline core {

namespace
{
    void checkTempoConversion (const tempo::Sequence& seq, BeatPosition b, TimePosition t)
    {
        {
            const auto beats = seq.toBeats (t);
            const auto diff = std::abs (beats.inBeats() - b.inBeats());
            CHECK_MESSAGE (diff <= 0.001,
                           (juce::String ("Converting TTTs to beats. Expected EEE beats, calculated CCC beats")
                                .replace ("TTT", juce::String (t.inSeconds())).replace ("EEE", juce::String (b.inBeats())).replace ("CCC", juce::String (beats.inBeats()))).toStdString());
        }

        {
            const auto time = seq.toTime (b);
            const auto diff = std::abs (time.inSeconds() - t.inSeconds());
            CHECK_MESSAGE (diff <= 0.001,
                           (juce::String ("Converting BBB beats to time. Expected EEEs, calculated CCCs")
                                .replace ("BBB", juce::String (b.inBeats())).replace ("EEE", juce::String (t.inSeconds())).replace ("CCC", juce::String (time.inSeconds()))).toStdString());
        }
    }

    void checkBarsAndBeats (tempo::Sequence::Position& pos, int bars, int beats)
    {
        auto barsBeats = pos.getBarsBeats();
        CHECK_EQ (barsBeats.bars, bars);
        CHECK_EQ (barsBeats.getWholeBeats(), beats);
    }

    /** Checks every conversion to and from bars, between the beats as well as on them, against a bar list built
        the simple way: a new time signature starts a new bar, however much of the last one was left.
        Returns the number of positions where any of them is wrong.
    */
    int countBarsAndBeatsErrors (const std::vector<tempo::TempoChange>& tempos,
                                 const std::vector<tempo::TimeSigChange>& timeSigs)
    {
        struct Bar { double startBeat; int numerator; };
        constexpr double endBeat = 40.0;
        std::vector<Bar> bars;

        for (size_t i = 0; i < timeSigs.size();)
        {
            // One that's the same as the last doesn't change anything
            auto next = i + 1;

            while (next < timeSigs.size() && timeSigs[next].numerator == timeSigs[i].numerator
                                          && timeSigs[next].denominator == timeSigs[i].denominator)
                ++next;

            const auto end = next < timeSigs.size() ? timeSigs[next].startBeat.inBeats() : endBeat + 20.0;

            for (auto b = timeSigs[i].startBeat.inBeats(); b < end; b += timeSigs[i].numerator)
                bars.push_back ({ b, timeSigs[i].numerator });

            i = next;
        }

        const tempo::Sequence seq (tempos, timeSigs, tempo::LengthOfOneBeat::dependsOnTimeSignature);
        tempo::Sequence::Position pos (seq), barStartPos (seq);
        auto isNear = [] (double v1, double v2) { return std::abs (v1 - v2) < 1.0e-6; };
        size_t bar = 0;
        int numErrors = 0;

        // From each barline to the ones either side
        for (size_t i = 1; bars[i].startBeat < endBeat; ++i)
        {
            for (int delta : { -1, 1 })
            {
                pos.set (BeatPosition::fromBeats (bars[i].startBeat));
                pos.addBars (delta);

                if (! isNear (pos.getBeats().inBeats(), bars[i + (size_t) delta].startBeat))
                    ++numErrors;
            }
        }

        for (double beat = 0.125; beat < endBeat; beat += 0.25)
        {
            while (bars[bar + 1].startBeat <= beat)
                ++bar;

            const auto beatInBar = beat - bars[bar].startBeat;
            const auto time = seq.toTime (BeatPosition::fromBeats (beat));
            pos.set (time);
            barStartPos.set (BeatPosition::fromBeats (bars[bar].startBeat));

            auto isExpected = [&] (tempo::BarsAndBeats bb)
            {
                return bb.bars == (int) bar && isNear (bb.beats.inBeats(), beatInBar) && bb.numerator == bars[bar].numerator;
            };

            if (! isExpected (seq.toBarsAndBeats (time))
                || ! isExpected (pos.getBarsBeats())
                || ! isNear (seq.toBeats (tempo::BarsAndBeats { (int) bar, BeatDuration::fromBeats (beatInBar) }).inBeats(), beat)
                || ! isNear (seq.toBeats (seq.toBarsAndBeats (time)).inBeats(), beat)
                || ! isNear (pos.getPPQTimeOfBarStart(), barStartPos.getPPQTime()))
               ++numErrors;
        }

        return numErrors;
    }

    /** The bars, beats and PPQ of a Sequence at one time, in dependsOnTimeSignature mode. */
    struct DefaultModeValues
    {
        double time;
        int bars;
        double beats, ppq, ppqOfBarStart, timeOfBarStart, timeOneBarOn, timeFromPPQ;
    };

    /** A 4/4 -> 7/8 -> 3/2 map with curved and stepped tempos, with the last change in the middle of a bar. */
    tempo::Sequence createMixedDefaultModeSequence()
    {
        auto beat = [] (double b) { return BeatPosition::fromBeats (b); };

        return tempo::Sequence ({{ beat (0), 120.0, 0.3f }, { beat (6), 90.0, -0.4f }, { beat (14), 140.0, 0.0f }, { beat (24), 100.0, 1.0f }},
                                {{ beat (0), 4, 4, false }, { beat (8), 7, 8, false }, { beat (20), 3, 2, false }},
                                tempo::LengthOfOneBeat::dependsOnTimeSignature);
    }

    std::vector<DefaultModeValues> getDefaultModeValues (const tempo::Sequence& seq)
    {
        std::vector<DefaultModeValues> values;

        for (int i = 0; i < 80; ++i)
        {
            const auto time = TimePosition::fromSeconds (0.05 + i * 0.29);
            tempo::Sequence::Position pos (seq);
            pos.set (time);
            const auto barsBeats = pos.getBarsBeats();

            DefaultModeValues v;
            v.time = time.inSeconds();
            v.bars = barsBeats.bars;
            v.beats = barsBeats.beats.inBeats();
            v.ppq = pos.getPPQTime();
            v.ppqOfBarStart = pos.getPPQTimeOfBarStart();
            v.timeOfBarStart = seq.toTime (tempo::BarsAndBeats { barsBeats.bars, {} }).inSeconds();
            v.timeOneBarOn = tempo::Sequence::Position (pos).addBars (1).inSeconds();

            tempo::Sequence::Position ppqPos (seq);
            ppqPos.setPPQTime (v.ppq);
            v.timeFromPPQ = ppqPos.getTime().inSeconds();

            values.push_back (v);
        }

        return values;
    }
}

TEST_SUITE ("tracktion_core")
{
    TEST_CASE ("Tempo")
    {
        using namespace tempo;

        SUBCASE ("BPM conversions")
        {
            CHECK (TimePosition (4s) * BeatsPerMinute { 60.0 } == BeatPosition::fromBeats (4));
            CHECK (BeatsPerMinute { 120.0 } * TimePosition (4s) == BeatPosition::fromBeats (8));
            CHECK (TimeDuration (1min) * BeatsPerMinute { 60.0 } == BeatDuration::fromBeats (60));
            CHECK (BeatsPerMinute { 120.0 } * TimeDuration (1min) == BeatDuration::fromBeats (120));

            CHECK (TimePosition (4s) * BeatsPerSecond { 1.0 } == BeatPosition::fromBeats (4));
            CHECK (BeatsPerSecond { 2.0 } * TimePosition (4s) == BeatPosition::fromBeats (8));
            CHECK (TimeDuration (1min) * BeatsPerSecond { 1.0 } == BeatDuration::fromBeats (60));
            CHECK (BeatsPerSecond { 2.0 } * TimeDuration (1min) == BeatDuration::fromBeats (120));

            CHECK (BeatPosition::fromBeats (4) * SecondsPerBeat { 1.0 } == TimePosition (4s));
            CHECK (SecondsPerBeat { 0.5 } * BeatPosition::fromBeats (8) == TimePosition (4s));
            CHECK (BeatDuration::fromBeats (60) * SecondsPerBeat { 1.0 } == TimeDuration (1min));
            CHECK (SecondsPerBeat { 0.5 } * BeatDuration::fromBeats (120) == TimeDuration (1min));
        }

        SUBCASE ("60bpm 4/4")
        {
            Sequence seq ({{ BeatPosition(), 60.0, 0.0f }},
                          {{ BeatPosition(), 4, 4, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            CHECK (seq.getKeyAt (0s) == Key());
            CHECK (seq.getKeyAt (1s) == Key());

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 1s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 4s);
            checkTempoConversion (seq, BeatPosition::fromBeats (60), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 2min);
        }

        SUBCASE ("60bpm 4/8")
        {
            Sequence seq ({{ BeatPosition(), 60.0, 0.0f }},
                          {{ BeatPosition(), 4, 8, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 0.5s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 2s);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (240), 2min);
        }

        SUBCASE ("60bpm 4/8 isAlwaysACrotchet")
        {
            Sequence seq ({{ BeatPosition(), 60.0, 0.0f }},
                          {{ BeatPosition(), 4, 8, false }},
                          tempo::LengthOfOneBeat::isAlwaysACrotchet);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 1s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 4s);
            checkTempoConversion (seq, BeatPosition::fromBeats (60), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 2min);
        }

        SUBCASE ("120bpm 4/4")
        {
            Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                          {{ BeatPosition(), 4, 4, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 0.5s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 2s);
            checkTempoConversion (seq, BeatPosition::fromBeats (8), 4s);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (240), 2min);
        }

        SUBCASE ("120bpm 8/8")
        {
            Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                          {{ BeatPosition(), 8, 8, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 0.25s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 1s);
            checkTempoConversion (seq, BeatPosition::fromBeats (8), 2s);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 0.5min);
            checkTempoConversion (seq, BeatPosition::fromBeats (240), 1min);
        }

        SUBCASE ("0b: 120bpm 4/4 c=0, 4b: 60bpm 4/4")
        {
            Sequence seq ({{ BeatPosition(), 120.0, 0.0f },
                           { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                          {{ BeatPosition(), 4, 4, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 0.525s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 2.711s);
            checkTempoConversion (seq, BeatPosition::fromBeats (8), 6.711s);
        }

        SUBCASE ("0b: 120bpm 4/4 c=-1, 4b: 60bpm 4/4")
        {
            Sequence seq ({{ BeatPosition(), 120.0, -1.0f },
                           { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                          {{ BeatPosition(), 4, 4, false }},
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 1s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 4s);
            checkTempoConversion (seq, BeatPosition::fromBeats (60), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 2min);
        }

        SUBCASE ("0b: 120bpm 4/4 c=-1 p=60 s=0, 4b: 60bpm 4/4 p=42 s=1")
        {
            Sequence seq ({{ BeatPosition(), 120.0, -1.0f },
                           { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                          {{ BeatPosition(), 4, 4, false }},
                          {{ BeatPosition(), {} },
                           { BeatPosition::fromBeats (4), { 42, 1 } } },
                          tempo::LengthOfOneBeat::dependsOnTimeSignature);

            checkTempoConversion (seq, {}, {});
            checkTempoConversion (seq, BeatPosition::fromBeats (1), 1s);
            checkTempoConversion (seq, BeatPosition::fromBeats (4), 4s);
            checkTempoConversion (seq, BeatPosition::fromBeats (60), 1min);
            checkTempoConversion (seq, BeatPosition::fromBeats (120), 2min);

            CHECK (seq.getKeyAt (0s) == Key());
            CHECK (seq.getKeyAt (1s) == Key());
            CHECK (seq.getKeyAt (seq.toTime (BeatPosition::fromBeats (3.0))) == Key());
            CHECK (seq.getKeyAt (seq.toTime (BeatPosition::fromBeats (4.0))) == Key { 42, 1 });
            CHECK (seq.getKeyAt (seq.toTime (BeatPosition::fromBeats (8.0))) == Key { 42, 1 });
        }
    }

    TEST_CASE ("tempo::Sequence")
    {
        SUBCASE ("Defaults")
        {
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);

            CHECK (pos.getTime() == TimePosition());
            CHECK (pos.getBeats() == BeatPosition());

            const auto barsBeats = pos.getBarsBeats();
            CHECK (barsBeats.bars == 0);
            CHECK (barsBeats.beats == BeatDuration());
            CHECK (barsBeats.getWholeBeats() == 0);
            CHECK (barsBeats.getFractionalBeats() == BeatDuration());
        }

        SUBCASE ("Simple sequence")
        {
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);

            pos.set (2s);
            CHECK (pos.getTime() == TimePosition (2s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (4));
            CHECK (pos.getBarsBeats().bars == 1);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (0));

            pos.add (2s);
            CHECK (pos.getTime() == TimePosition (4s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (8));
            CHECK (pos.getBarsBeats().bars == 2);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (0));

            pos.set (BeatPosition::fromBeats (12));
            CHECK (pos.getTime() == TimePosition (6s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (12));
            CHECK (pos.getBarsBeats().bars == 3);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (0));

            pos.add (BeatDuration::fromBeats (2));
            CHECK (pos.getTime() == TimePosition (7s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (14));
            CHECK (pos.getBarsBeats().bars == 3);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (2));

            pos.addBars (1);
            CHECK (pos.getTime() == TimePosition (9s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (18));
            CHECK (pos.getBarsBeats().bars == 4);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (2));

            pos.set (tempo::BarsAndBeats ({ 5, BeatDuration::fromBeats (1) }));
            CHECK (pos.getTime() == TimePosition (10.5s));
            CHECK (pos.getBeats() == BeatPosition::fromBeats (21));
            CHECK (pos.getBarsBeats().bars == 5);
            CHECK (pos.getBarsBeats().beats == BeatDuration::fromBeats (1));
        }

        SUBCASE ("Positive sequences")
        {
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);
            pos.set (TimePosition());

            checkBarsAndBeats (pos, 0, 0);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 1);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 2);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 3);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 1, 0);

            pos.addBars (1);
            checkBarsAndBeats (pos, 2, 0);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 2, 1);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 2, 2);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 2, 3);
        }

        SUBCASE ("Negative sequences")
        {
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 0.0f }},
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);
            pos.set (TimePosition());
            pos.addBars (-2);

            checkBarsAndBeats (pos, -2, 0);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -2, 1);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -2, 2);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -2, 3);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -1, 0);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -1, 1);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -1, 2);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, -1, 3);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 0);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 1);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 2);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 0, 3);
            pos.add (BeatDuration::fromBeats (1.0));
            checkBarsAndBeats (pos, 1, 0);
            pos.add (BeatDuration::fromBeats (1.0));
        }

        SUBCASE ("Next changes")
        {
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 1.0f },
                                  { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);

            CHECK (pos.getTimeOfNextChange() == 2s);
            CHECK (pos.getBeatOfNextChange() == BeatPosition::fromBeats (4));

            pos.set (BeatPosition::fromBeats (10));
            CHECK (pos.getTimeOfNextChange() == 2s);
            CHECK (pos.getBeatOfNextChange() == BeatPosition::fromBeats (4));
        }

        SUBCASE ("Multple change sequence")
        {
            {
                tempo::Sequence seq ({{ BeatPosition(), 120.0, 0.0f },
                                      { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                                     {{ BeatPosition(), 4, 4, false }},
                                     tempo::LengthOfOneBeat::dependsOnTimeSignature);
                tempo::Sequence::Position pos (seq);

                pos.set (0.525s);
                CHECK (std::abs (pos.getBeats().inBeats() - BeatPosition::fromBeats (1).inBeats()) <= 0.001);
                pos.add (2.186s);
                CHECK (std::abs (pos.getBeats().inBeats() - BeatPosition::fromBeats (4).inBeats()) <= 0.001);
                pos.addBars (1);
                CHECK (std::abs (pos.getTime().inSeconds() - 6.711) <= 0.001);

                pos.set (BeatPosition::fromBeats (1));
                CHECK (std::abs (pos.getTime().inSeconds() - TimePosition (0.525s).inSeconds()) <= 0.001);
                pos.add (BeatPosition::fromBeats (4) - pos.getBeats());
                CHECK (std::abs (pos.getTime().inSeconds() - TimePosition (2.711s).inSeconds()) <= 0.001);
                pos.add (TimeDuration (4s));
                CHECK (std::abs (pos.getBeats().inBeats() - BeatPosition::fromBeats (8).inBeats()) <= 0.001);

                CHECK (pos.getBeatOfNextChange() == BeatPosition::fromBeats (4));
            }

            {
                tempo::Sequence seq ({{ BeatPosition(), 120.0, -1.0f },
                                      { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                                     {{ BeatPosition(), 4, 4, false }},
                                     tempo::LengthOfOneBeat::dependsOnTimeSignature);
                tempo::Sequence::Position pos (seq);

                pos.set (1s);
                CHECK (pos.getBeats() == BeatPosition::fromBeats (1));
                pos.add (3s);
                CHECK (pos.getBeats() == BeatPosition::fromBeats (4));
                pos.add (BeatDuration::fromBeats (56));
                CHECK (pos.getTime() == 1min);
                pos.add (1min);
                CHECK (pos.getTime() == 2min);
            }

            {
                tempo::Sequence seq ({{ BeatPosition(), 120.0, -1.0f },
                                      { BeatPosition::fromBeats (4), 60.0, 0.0f } },
                                     {{ BeatPosition(), 4, 4, false }},
                                     {{ BeatPosition(), {} },
                                      { BeatPosition::fromBeats (4), { 42, 1 } } },
                                     tempo::LengthOfOneBeat::dependsOnTimeSignature);

                tempo::Sequence::Position pos (seq);

                CHECK (pos.getKey() == tempo::Key());
                pos.set (1s);
                CHECK (pos.getBeats() == BeatPosition::fromBeats (1));
                CHECK (pos.getKey() == tempo::Key());
                pos.add (3s);
                CHECK (pos.getBeats() == BeatPosition::fromBeats (4));
                CHECK (pos.getKey() == tempo::Key { 42, 1 });
                pos.add (BeatDuration::fromBeats (56));
                CHECK (pos.getKey() == tempo::Key { 42, 1 });
                CHECK (pos.getTime() == 1min);
                pos.add (1min);
                CHECK (pos.getTime() == 2min);
                CHECK (pos.getKey() == tempo::Key { 42, 1 });
            }
        }

        SUBCASE ("Position follows the sequence being replaced")
        {
            // The engine replaces the sequence in place when the tempo changes, and
            // Positions referring to it carry on being used
            tempo::Sequence seq ({{ BeatPosition(), 120.0, 1.0f }, { BeatPosition::fromBeats (8), 240.0, 1.0f }},
                                 {{ BeatPosition(), 4, 4, false }},
                                 tempo::LengthOfOneBeat::isAlwaysACrotchet);
            tempo::Sequence::Position pos (seq);

            pos.set (4.5s);
            CHECK (pos.getBeats().inBeats() == doctest::Approx (10.0));

            // Moving the tempo change to beat 12 puts 5s back in the first section
            seq = tempo::Sequence ({{ BeatPosition(), 120.0, 1.0f }, { BeatPosition::fromBeats (12), 240.0, 1.0f }},
                                   {{ BeatPosition(), 4, 4, false }},
                                   tempo::LengthOfOneBeat::isAlwaysACrotchet);

            pos.set (5s);
            CHECK (pos.getBeats().inBeats() == doctest::Approx (seq.toBeats (5s).inBeats()));
            CHECK (pos.getTempo() == doctest::Approx (120.0));
        }
    }

    TEST_CASE ("tempo::Sequence: bars and beats across time signature changes")
    {
        auto beat = [] (double b) { return BeatPosition::fromBeats (b); };
        const std::vector<tempo::TempoChange> constantTempo {{ beat (0), 120.0, 1.0f }};

        SUBCASE ("A change inside a bar cuts it short")
        {
            // 4/4 to 3/4 on the third beat of the third bar
            tempo::Sequence seq (constantTempo, {{ beat (0), 4, 4, false }, { beat (10), 3, 4, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);
            pos.set (beat (8));

            for (auto [bar, beatInBar] : { std::pair (2, 0), { 2, 1 }, { 3, 0 }, { 3, 1 }, { 3, 2 }, { 4, 0 }, { 4, 1 }, { 4, 2 }, { 5, 0 } })
            {
                checkBarsAndBeats (pos, bar, beatInBar);
                pos.add (BeatDuration::fromBeats (1));
            }
        }

        SUBCASE ("Changes on a barline")
        {
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 4, 4, false }, { beat (8), 3, 4, false }}), 0);
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 4, 4, false }, { beat (8), 7, 8, false }, { beat (15), 2, 2, false }}), 0);
        }

        SUBCASE ("Changes inside a bar")
        {
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 4, 4, false }, { beat (10), 3, 4, false }}), 0);
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 3, 4, false }, { beat (7), 4, 4, false }}), 0);
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 6, 8, false }, { beat (15), 2, 4, false }}), 0);
        }

        SUBCASE ("The same time signature again doesn't start a bar")
        {
            // E.g. to turn triplets on
            tempo::Sequence seq (constantTempo, {{ beat (0), 4, 4, false }, { beat (10), 4, 4, true }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            tempo::Sequence::Position pos (seq);
            pos.set (beat (10));
            checkBarsAndBeats (pos, 2, 2);
            pos.set (beat (12));
            checkBarsAndBeats (pos, 3, 0);
        }

        SUBCASE ("Beats past the end of a short bar carry on in to the next")
        {
            tempo::Sequence seq (constantTempo, {{ beat (0), 4, 4, false }, { beat (10), 3, 8, false }},
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            CHECK_EQ (seq.toBeats (tempo::BarsAndBeats { 2, BeatDuration::fromBeats (3) }).inBeats(), doctest::Approx (11.0));
        }

        SUBCASE ("Several changes close together")
        {
            const std::vector<tempo::TimeSigChange> sixEightToTwoFour {{ beat (0), 6, 8, false }, { beat (15), 2, 4, false }};
            CHECK_EQ (countBarsAndBeatsErrors ({{ beat (0), 120.0, 1.0f }, { beat (15.5), 90.0, 1.0f }}, sixEightToTwoFour), 0);
            CHECK_EQ (countBarsAndBeatsErrors ({{ beat (0), 120.0, 1.0f }, { beat (14), 120.0, 0.5f }, { beat (20), 60.0, 1.0f }}, sixEightToTwoFour), 0);
            CHECK_EQ (countBarsAndBeatsErrors (constantTempo, {{ beat (0), 7, 4, false }, { beat (8), 2, 4, false }, { beat (9), 5, 4, false }}), 0);
        }

        SUBCASE ("Random changes")
        {
            juce::Random r (42);
            int numBadSequences = 0;

            for (int i = 0; i < 500; ++i)
            {
                auto timeSigAt = [&] (double b) { return tempo::TimeSigChange { beat (b), 2 + r.nextInt (6), 4 << r.nextInt (2), false }; };
                std::vector<tempo::TimeSigChange> timeSigs { timeSigAt (0.0) };
                std::vector<tempo::TempoChange> tempos (constantTempo);

                for (double b = 1 + r.nextInt (8); b < 30.0; b += 1 + r.nextInt (12))
                    timeSigs.push_back (timeSigAt (b));

                for (double b = 0.5 * (1 + r.nextInt (16)); b < 30.0; b += 0.5 * (1 + r.nextInt (16)))
                    tempos.push_back ({ beat (b), 60.0 + r.nextInt (120), 1.0f });

                if (countBarsAndBeatsErrors (tempos, timeSigs) > 0)
                    ++numBadSequences;
            }

            CHECK_EQ (numBadSequences, 0);
        }
    }

    TEST_CASE ("tempo::Sequence: bars and PPQ for both lengths of beat")
    {
        auto beat = [] (double b) { return BeatPosition::fromBeats (b); };
        const std::vector<tempo::TempoChange> constantTempo {{ beat (0), 120.0, 1.0f }};

        // The bars and PPQ are the same in seconds and quarter notes whatever a beat is
        for (auto lengthOfOneBeat : { tempo::LengthOfOneBeat::dependsOnTimeSignature, tempo::LengthOfOneBeat::isAlwaysACrotchet })
        {
            const bool isAlwaysACrotchet = lengthOfOneBeat == tempo::LengthOfOneBeat::isAlwaysACrotchet;
            INFO ("isAlwaysACrotchet: " << isAlwaysACrotchet);

            {
                // 7/8: a bar is 1.75s and 3.5 quarter notes
                tempo::Sequence seq (constantTempo, {{ beat (0), 7, 8, false }}, lengthOfOneBeat);
                tempo::Sequence::Position pos (seq);

                pos.set (1.75s);
                checkBarsAndBeats (pos, 1, 0);
                CHECK_EQ (pos.getPPQTime(), doctest::Approx (3.5));

                pos.set (2.0s);
                checkBarsAndBeats (pos, 1, 1);
                CHECK_EQ (seq.toBarsAndBeats (2.0s).bars, 1);
                CHECK_EQ (seq.toBarsAndBeats (2.0s).beats.inBeats(), doctest::Approx (1.0));
                CHECK_EQ (pos.getPPQTimeOfBarStart(), doctest::Approx (3.5));

                CHECK_EQ (seq.toTime (tempo::BarsAndBeats { 1, {} }).inSeconds(), doctest::Approx (1.75));
                CHECK_EQ (seq.toTime (tempo::BarsAndBeats { 1, BeatDuration::fromBeats (2) }).inSeconds(), doctest::Approx (2.25));
                CHECK_EQ (seq.toBeats (tempo::BarsAndBeats { 1, {} }).inBeats(), doctest::Approx (isAlwaysACrotchet ? 3.5 : 7.0));

                pos.set (0.25s);
                CHECK_EQ (pos.addBars (1).inSeconds(), doctest::Approx (2.0));
                CHECK_EQ (pos.addBars (2).inSeconds(), doctest::Approx (5.5));

                pos.setPPQTime (3.5);
                CHECK_EQ (pos.getTime().inSeconds(), doctest::Approx (1.75));
                pos.setPPQTime (4.0);
                CHECK_EQ (pos.getTime().inSeconds(), doctest::Approx (2.0));
            }

            {
                // 3/2: a bar is 3s and 6 quarter notes
                tempo::Sequence seq (constantTempo, {{ beat (0), 3, 2, false }}, lengthOfOneBeat);
                tempo::Sequence::Position pos (seq);

                pos.set (3.0s);
                checkBarsAndBeats (pos, 1, 0);
                CHECK_EQ (pos.getPPQTime(), doctest::Approx (6.0));

                pos.set (4.0s);
                checkBarsAndBeats (pos, 1, 1);
                CHECK_EQ (pos.getPPQTimeOfBarStart(), doctest::Approx (6.0));

                CHECK_EQ (seq.toTime (tempo::BarsAndBeats { 1, BeatDuration::fromBeats (1) }).inSeconds(), doctest::Approx (4.0));

                pos.set (1.0s);
                CHECK_EQ (pos.addBars (1).inSeconds(), doctest::Approx (4.0));

                pos.setPPQTime (8.0);
                CHECK_EQ (pos.getTime().inSeconds(), doctest::Approx (4.0));
            }

            {
                // 4/4 -> 7/8 -> 3/2, each change on a barline
                tempo::Sequence seq (constantTempo,
                                     {{ beat (0), 4, 4, false }, { beat (4), 7, 8, false }, { beat (isAlwaysACrotchet ? 11 : 18), 3, 2, false }},
                                     lengthOfOneBeat);
                tempo::Sequence::Position pos (seq);
                int bar = 0;

                for (auto [barStartSeconds, barStartPPQ] : { std::pair (0.0, 0.0), { 2.0, 4.0 }, { 3.75, 7.5 }, { 5.5, 11.0 }, { 8.5, 17.0 } })
                {
                    INFO ("Bar " << bar);
                    CHECK_EQ (seq.toTime (tempo::BarsAndBeats { bar, {} }).inSeconds(), doctest::Approx (barStartSeconds));

                    pos.set (TimePosition::fromSeconds (barStartSeconds + 0.1));
                    CHECK_EQ (pos.getBarsBeats().bars, bar);
                    CHECK_EQ (seq.toBarsAndBeats (pos.getTime()).bars, bar);
                    CHECK_EQ (pos.getPPQTimeOfBarStart(), doctest::Approx (barStartPPQ));

                    pos.set (TimePosition::fromSeconds (barStartSeconds));
                    CHECK_EQ (pos.getPPQTime(), doctest::Approx (barStartPPQ));

                    pos.setPPQTime (barStartPPQ);
                    CHECK_EQ (pos.getTime().inSeconds(), doctest::Approx (barStartSeconds));

                    ++bar;
                }
            }

            {
                // 4/4 -> 6/8 two crotchets in to the first bar -> 3/4 one crotchet in to the second 6/8 bar.
                // Each change starts a new bar, cutting the one before it short
                tempo::Sequence seq (constantTempo,
                                     {{ beat (0), 4, 4, false }, { beat (2), 6, 8, false }, { beat (isAlwaysACrotchet ? 6 : 10), 3, 4, false }},
                                     lengthOfOneBeat);
                tempo::Sequence::Position pos (seq);
                int bar = 0;

                for (auto [barStartSeconds, barStartPPQ] : { std::pair (0.0, 0.0), { 1.0, 2.0 }, { 2.5, 5.0 }, { 3.0, 6.0 }, { 4.5, 9.0 }, { 6.0, 12.0 } })
                {
                    INFO ("Bar " << bar);
                    CHECK_EQ (seq.toTime (tempo::BarsAndBeats { bar, {} }).inSeconds(), doctest::Approx (barStartSeconds));

                    pos.set (TimePosition::fromSeconds (barStartSeconds + 0.1));
                    CHECK_EQ (pos.getBarsBeats().bars, bar);
                    CHECK_EQ (seq.toBarsAndBeats (pos.getTime()).bars, bar);
                    CHECK_EQ (pos.getPPQTimeOfBarStart(), doctest::Approx (barStartPPQ));

                    pos.set (TimePosition::fromSeconds (barStartSeconds));
                    CHECK_EQ (pos.getPPQTime(), doctest::Approx (barStartPPQ));

                    pos.setPPQTime (barStartPPQ);
                    CHECK_EQ (pos.getTime().inSeconds(), doctest::Approx (barStartSeconds));

                    ++bar;
                }

                // The second quaver of the cut short 6/8 bar and the second crotchet of the first 3/4 bar
                pos.set (2.75s);
                checkBarsAndBeats (pos, 2, 1);
                pos.set (3.5s);
                checkBarsAndBeats (pos, 3, 1);
                CHECK_EQ (pos.addBars (1).inSeconds(), doctest::Approx (5.0));
            }
        }
    }

    TEST_CASE ("tempo::Sequence: a time signature without a numerator or denominator is treated as having 1")
    {
        const std::vector<tempo::TempoChange> constantTempo {{ BeatPosition(), 120.0, 1.0f }};

        for (auto lengthOfOneBeat : { tempo::LengthOfOneBeat::dependsOnTimeSignature, tempo::LengthOfOneBeat::isAlwaysACrotchet })
        {
            INFO ("isAlwaysACrotchet: " << (lengthOfOneBeat == tempo::LengthOfOneBeat::isAlwaysACrotchet));

            for (auto [numerator, denominator] : { std::pair (0, 0), { 0, 4 }, { 4, 0 }, { -3, -8 } })
            {
                INFO (numerator << "/" << denominator);
                const tempo::Sequence seq (constantTempo, {{ BeatPosition(), numerator, denominator, false }}, lengthOfOneBeat);
                const tempo::Sequence expected (constantTempo,
                                                {{ BeatPosition(), std::max (1, numerator), std::max (1, denominator), false }},
                                                lengthOfOneBeat);
                CHECK_EQ (seq.hash(), expected.hash());

                tempo::Sequence::Position pos (seq), expectedPos (expected);

                for (auto time : { 0.0s, 0.3s, 2.0s, 7.9s })
                {
                    pos.set (time);
                    expectedPos.set (time);
                    CHECK_GT (pos.getTimeSignature().numerator, 0);
                    CHECK_GT (pos.getTimeSignature().denominator, 0);
                    CHECK_EQ (pos.getBarsBeats().bars, expectedPos.getBarsBeats().bars);
                    CHECK_EQ (pos.getBarsBeats().beats.inBeats(), doctest::Approx (expectedPos.getBarsBeats().beats.inBeats()));
                    CHECK_EQ (pos.getPPQTimeOfBarStart(), doctest::Approx (expectedPos.getPPQTimeOfBarStart()));
                    CHECK_EQ (pos.addBars (1).inSeconds(), doctest::Approx (expectedPos.addBars (1).inSeconds()));
                }
            }
        }
    }

    TEST_CASE ("tempo::Sequence: hash depends on the length of a beat")
    {
        auto createSequence = [] (tempo::LengthOfOneBeat lengthOfOneBeat)
        {
            return tempo::Sequence ({{ BeatPosition(), 120.0, 1.0f }}, {{ BeatPosition(), 7, 8, false }}, lengthOfOneBeat);
        };

        CHECK_NE (createSequence (tempo::LengthOfOneBeat::dependsOnTimeSignature).hash(),
                  createSequence (tempo::LengthOfOneBeat::isAlwaysACrotchet).hash());
    }

    TEST_CASE ("tempo::Sequence: dependsOnTimeSignature values are unchanged")
    {
        // Recorded before isAlwaysACrotchet's bars and PPQ were fixed (Tracktion/tracktion_engine#521),
        // which left this mode's arithmetic as it was. They match exactly on the Mac that recorded them,
        // the tolerance allows for other platforms' maths libraries and floating point contraction.
        const DefaultModeValues expected[] =
        {
            { 0x1.999999999999ap-5, 0, 0x1.999999999999ap-4, 0x1.999999999999ap-4, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.999999999999ap-5 },
            { 0x1.5c28f5c28f5c2p-2, 0, 0x1.5a5a281a75e94p-1, 0x1.5a5a281a75e9bp-1, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.5c28f5c28f5c2p-2 },
            { 0x1.428f5c28f5c29p-1, 0, 0x1.3eb1365cfcb1cp+0, 0x1.3eb1365cfcb1cp+0, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.428f5c28f5c29p-1 },
            { 0x1.d70a3d70a3d7p-1, 0, 0x1.cddbb28de5d08p+0, 0x1.cddbb28de5d05p+0, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.d70a3d70a3d7p-1 },
            { 0x1.35c28f5c28f5cp+0, 0, 0x1.2d48f6235af56p+1, 0x1.2d48f6235af57p+1, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.35c28f5c28f5cp+0 },
            { 0x1.8p+0, 0, 0x1.725011b2b9c86p+1, 0x1.725011b2b9c87p+1, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.8p+0 },
            { 0x1.ca3d70a3d70a3p+0, 0, 0x1.b5e5e086264bdp+1, 0x1.b5e5e086264bcp+1, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.ca3d70a3d70a2p+0 },
            { 0x1.0a3d70a3d70a4p+1, 0, 0x1.f7ea9b6db4b6dp+1, 0x1.f7ea9b6db4b6cp+1, 0x0p+0, 0x0p+0, 0x1.0ed4143b8ede9p+1, 0x1.0a3d70a3d70a4p+1 },
            { 0x1.2f5c28f5c28f5p+1, 1, 0x1.c1de59570dae8p-2, 0x1.1c1de59570dbp+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.2f5c28f5c28f6p+1 },
            { 0x1.547ae147ae147p+1, 1, 0x1.dad0b6da9d0dcp-1, 0x1.3b5a16db53a1bp+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.547ae147ae147p+1 },
            { 0x1.7999999999999p+1, 1, 0x1.6657c4269b60ep+0, 0x1.5995f109a6d83p+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.7999999999999p+1 },
            { 0x1.9eb851eb851ebp+1, 1, 0x1.daf2926ae949ep+0, 0x1.76bca49aba528p+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.9eb851eb851ebp+1 },
            { 0x1.c3d70a3d70a3dp+1, 1, 0x1.264c8bcceca6p+1, 0x1.932645e676531p+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.c3d70a3d70a3dp+1 },
            { 0x1.e8f5c28f5c28fp+1, 1, 0x1.621104054dc6fp+1, 0x1.b1088202a6e37p+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.e8f5c28f5c28fp+1 },
            { 0x1.070a3d70a3d7p+2, 1, 0x1.a13233024648ap+1, 0x1.d099198123245p+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.070a3d70a3d7p+2 },
            { 0x1.1999999999999p+2, 1, 0x1.e366d910abd6p+1, 0x1.f1b36c8855eafp+2, 0x1p+2, 0x1.0ed4143b8ede9p+1, 0x1.0ed4143b8ede9p+1, 0x1.1999999999999p+2 },
            { 0x1.2c28f5c28f5c2p+2, 2, 0x1.255a9fed26688p-1, 0x1.092ad4ff69334p+3, 0x1p+3, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.2c28f5c28f5c2p+2 },
            { 0x1.3eb851eb851ebp+2, 2, 0x1.b87fd8f42a0bcp+0, 0x1.1b87fd8f42a0bp+3, 0x1p+3, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.3eb851eb851ebp+2 },
            { 0x1.5147ae147ae14p+2, 2, 0x1.77aef061eaf08p+1, 0x1.2ef5de0c3d5e1p+3, 0x1p+3, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.5147ae147ae14p+2 },
            { 0x1.63d70a3d70a3dp+2, 2, 0x1.0d1ca338204bep+2, 0x1.434728ce0813p+3, 0x1p+3, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.63d70a3d70a3dp+2 },
            { 0x1.7666666666666p+2, 2, 0x1.615b852baefbdp+2, 0x1.5856e14aebbfp+3, 0x1p+3, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.7666666666666p+2 },
            { 0x1.88f5c28f5c28fp+2, 2, 0x1.b72bb8e8bcaa2p+2, 0x1.6dcaee3a2f2a6p+3, 0x1.ffffffffffffbp+2, 0x1.21615c5a7887fp+2, 0x1.0ed4143b8ede9p+1, 0x1.88f5c28f5c28fp+2 },
            { 0x1.9b851eb851eb8p+2, 3, 0x1.28e073e1c063cp+0, 0x1.828e073e1c05dp+3, 0x1.6fffffffffff9p+3, 0x1.8ae64a1cf6242p+2, 0x1.0ed4143b8ede9p+1, 0x1.9b851eb851eb8p+2 },
            { 0x1.ae147ae147ae1p+2, 3, 0x1.343d39eb813cep+1, 0x1.9687a73d70273p+3, 0x1.6fffffffffff9p+3, 0x1.8ae64a1cf6242p+2, 0x1.0ed4143b8ede9p+1, 0x1.ae147ae147ae1p+2 },
            { 0x1.c0a3d70a3d70ap+2, 3, 0x1.cdfa388276b71p+1, 0x1.a9bf47104ed67p+3, 0x1.6fffffffffff9p+3, 0x1.8ae64a1cf6242p+2, 0x1.0ed4143b8ede9p+1, 0x1.c0a3d70a3d70ap+2 },
            { 0x1.d333333333333p+2, 3, 0x1.30f0e89dd0b5cp+2, 0x1.bc3c3a27742dp+3, 0x1.6fffffffffff9p+3, 0x1.8ae64a1cf6242p+2, 0x1.0ed4143b8ede9p+1, 0x1.d333333333333p+2 },
            { 0x1.e5c28f5c28f5cp+2, 4, 0x1.0f0080e744e6p-2, 0x1.d0f0080e744fap+3, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.e5c28f5c28f5cp+2 },
            { 0x1.f851eb851eb85p+2, 4, 0x1.159ad43cd8c7cp-1, 0x1.e2b35a879b1a3p+3, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.f851eb851eb85p+2 },
            { 0x1.0570a3d70a3d7p+3, 4, 0x1.a25b548cb9574p-1, 0x1.f44b6a91972c3p+3, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.0570a3d70a3d7p+3 },
            { 0x1.0eb851eb851ebp+3, 4, 0x1.16e22649bd18ep+0, 0x1.02dc44c937a3cp+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.0eb851eb851ecp+3 },
            { 0x1.18p+3, 4, 0x1.5bec299116e47p+0, 0x1.0b7d853222dd3p+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.18p+3 },
            { 0x1.2147ae147ae14p+3, 4, 0x1.a04d057d9bcep+0, 0x1.1409a0afb37a6p+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.2147ae147ae13p+3 },
            { 0x1.2a8f5c28f5c29p+3, 4, 0x1.e4061192d6ee8p+0, 0x1.1c80c2325ade7p+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.2a8f5c28f5c29p+3 },
            { 0x1.33d70a3d70a3dp+3, 4, 0x1.138c55d0f2963p+1, 0x1.24e315743ca63p+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.33d70a3d70a3dp+3 },
            { 0x1.3d1eb851eb852p+3, 4, 0x1.34c31bfb23c5p+1, 0x1.2d30c6fec8f1ep+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.3d1eb851eb852p+3 },
            { 0x1.4666666666666p+3, 4, 0x1.55a810c2312a4p+1, 0x1.356a04308c4b3p+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.4666666666666p+3 },
            { 0x1.4fae147ae147ap+3, 4, 0x1.763bed0cdec7fp+1, 0x1.3d8efb4337b2ap+4, 0x1.c000000000014p+3, 0x1.d7113c38680aep+2, 0x1.0ed4143b8ede9p+1, 0x1.4fae147ae147ap+3 },
            { 0x1.58f5c28f5c28fp+3, 5, 0x1.67f6d478df549p-3, 0x1.459fdb51e37dfp+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.58f5c28f5c28fp+3 },
            { 0x1.623d70a3d70a3p+3, 5, 0x1.b39a8bf1fb8f8p-2, 0x1.4d9cd45f8fdd2p+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.623d70a3d70a3p+3 },
            { 0x1.6b851eb851eb8p+3, 5, 0x1.586175de603p-1, 0x1.5586175de603ap+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.6b851eb851eb8p+3 },
            { 0x1.74cccccccccccp+3, 5, 0x1.d5bd6343d2034p-1, 0x1.5d5bd6343d20dp+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.74cccccccccccp+3 },
            { 0x1.7e147ae147ae1p+3, 5, 0x1.28f21e3734176p+0, 0x1.651e43c6e6838p+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.7e147ae147aep+3 },
            { 0x1.875c28f5c28f5p+3, 5, 0x1.66cffc1511f51p+0, 0x1.6cd9ff82a23f4p+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.875c28f5c28f5p+3 },
            { 0x1.90a3d70a3d70ap+3, 5, 0x1.a4add9f2efd32p+0, 0x1.7495bb3e5dfbp+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.90a3d70a3d70ap+3 },
            { 0x1.99eb851eb851ep+3, 5, 0x1.e28bb7d0cdb0dp+0, 0x1.7c5176fa19b6bp+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.99eb851eb851ep+3 },
            { 0x1.a333333333333p+3, 5, 0x1.1034cad755c77p+1, 0x1.840d32b5d5728p+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.a333333333334p+3 },
            { 0x1.ac7ae147ae147p+3, 5, 0x1.2f23b9c644b64p+1, 0x1.8bc8ee71912e3p+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.ac7ae147ae147p+3 },
            { 0x1.b5c28f5c28f5cp+3, 5, 0x1.4e12a8b533a55p+1, 0x1.9384aa2d4ce9fp+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.b5c28f5c28f5cp+3 },
            { 0x1.bf0a3d70a3d7p+3, 5, 0x1.6d0197a422943p+1, 0x1.9b4065e908a5ap+4, 0x1.400000000000ap+4, 0x1.527863097d0e8p+3, 0x1.0ed4143b8ede9p+1, 0x1.bf0a3d70a3d7p+3 },
            { 0x1.c851eb851eb85p+3, 6, 0x1.7e10d2623066bp-4, 0x1.a2fc21a4c4616p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.c851eb851eb84p+3 },
            { 0x1.d199999999999p+3, 6, 0x1.56fbac1003906p-2, 0x1.aab7dd60801d2p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.d199999999999p+3 },
            { 0x1.dae147ae147aep+3, 6, 0x1.273991c3bd846p-1, 0x1.b273991c3bd8ep+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.dae147ae147aep+3 },
            { 0x1.e428f5c28f5c2p+3, 6, 0x1.a2f54d7f793fbp-1, 0x1.ba2f54d7f794ap+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.e428f5c28f5c3p+3 },
            { 0x1.ed70a3d70a3d6p+3, 6, 0x1.0f58849d9a7d8p+0, 0x1.c1eb1093b3505p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.ed70a3d70a3d6p+3 },
            { 0x1.f6b851eb851ebp+3, 6, 0x1.4d36627b785bap+0, 0x1.c9a6cc4f6f0c1p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.f6b851eb851ebp+3 },
            { 0x1.fffffffffffffp+3, 6, 0x1.8b14405956394p+0, 0x1.d162880b2ac7cp+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.ffffffffffffep+3 },
            { 0x1.04a3d70a3d70ap+4, 6, 0x1.c8f21e3734176p+0, 0x1.d91e43c6e6838p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.04a3d70a3d70ap+4 },
            { 0x1.0947ae147ae14p+4, 6, 0x1.0367fe0a88fa8p+1, 0x1.e0d9ff82a23f4p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.0947ae147ae14p+4 },
            { 0x1.0deb851eb851ep+4, 6, 0x1.2256ecf977e96p+1, 0x1.e895bb3e5dfafp+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.0deb851eb851ep+4 },
            { 0x1.128f5c28f5c29p+4, 6, 0x1.4145dbe866d8ap+1, 0x1.f05176fa19b6cp+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.128f5c28f5c29p+4 },
            { 0x1.1733333333333p+4, 6, 0x1.6034cad755c77p+1, 0x1.f80d32b5d5728p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.1733333333333p+4 },
            { 0x1.1bd70a3d70a3dp+4, 6, 0x1.7f23b9c644b64p+1, 0x1.ffc8ee71912e3p+4, 0x1.a00000000000ap+4, 0x1.c4bcf658ffddcp+3, 0x1.0ed4143b8ede9p+1, 0x1.1bd70a3d70a3dp+4 },
            { 0x1.207ae147ae147p+4, 7, 0x1.e12a8b533a52p-3, 0x1.03c25516a674fp+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.207ae147ae147p+4 },
            { 0x1.251eb851eb852p+4, 7, 0x1.e80cbd2114a3p-2, 0x1.07a032f48452ep+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.251eb851eb852p+4 },
            { 0x1.29c28f5c28f5cp+4, 7, 0x1.6fc21a4c460ccp-1, 0x1.0b7e10d26230bp+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.29c28f5c28f5cp+4 },
            { 0x1.2e66666666666p+4, 7, 0x1.eb7dd60801c8p-1, 0x1.0f5beeb0400e9p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.2e66666666666p+4 },
            { 0x1.330a3d70a3d7p+4, 7, 0x1.339cc8e1dec1cp+0, 0x1.1339cc8e1dec6p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.330a3d70a3d6fp+4 },
            { 0x1.37ae147ae147bp+4, 7, 0x1.717aa6bfbca04p+0, 0x1.1717aa6bfbca5p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.37ae147ae147bp+4 },
            { 0x1.3c51eb851eb85p+4, 7, 0x1.af58849d9a7ep+0, 0x1.1af58849d9a83p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.3c51eb851eb86p+4 },
            { 0x1.40f5c28f5c28fp+4, 7, 0x1.ed36627b785b8p+0, 0x1.1ed36627b786p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.40f5c28f5c28ep+4 },
            { 0x1.4599999999999p+4, 7, 0x1.158a202cab1cap+1, 0x1.22b144059563ep+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.4599999999999p+4 },
            { 0x1.4a3d70a3d70a3p+4, 7, 0x1.34790f1b9a0b8p+1, 0x1.268f21e37341cp+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.4a3d70a3d70a4p+4 },
            { 0x1.4ee147ae147aep+4, 7, 0x1.5367fe0a88facp+1, 0x1.2a6cffc1511fap+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.4ee147ae147aep+4 },
            { 0x1.53851eb851eb8p+4, 7, 0x1.7256ecf977e98p+1, 0x1.2e4add9f2efd8p+5, 0x1.0000000000005p+5, 0x1.1bf814c619888p+4, 0x1.0ed4143b8ede9p+1, 0x1.53851eb851eb8p+4 },
            { 0x1.5828f5c28f5c2p+4, 8, 0x1.145dbe866d86p-3, 0x1.3228bb7d0cdb6p+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.5828f5c28f5c2p+4 },
            { 0x1.5ccccccccccccp+4, 8, 0x1.81a656baae3ap-2, 0x1.3606995aeab94p+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.5cccccccccccdp+4 },
            { 0x1.6170a3d70a3d7p+4, 8, 0x1.3c8ee71912dap-1, 0x1.39e47738c8972p+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.6170a3d70a3d8p+4 },
            { 0x1.66147ae147ae1p+4, 8, 0x1.b84aa2d4ce95p-1, 0x1.3dc25516a675p+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.66147ae147ae2p+4 },
            { 0x1.6ab851eb851ebp+4, 8, 0x1.1a032f4845284p+0, 0x1.41a032f48452dp+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.6ab851eb851ebp+4 },
            { 0x1.6f5c28f5c28f5p+4, 8, 0x1.57e10d262306p+0, 0x1.457e10d26230bp+5, 0x1.3000000000005p+5, 0x1.5591ae5fb3222p+4, 0x1.0ed4143b8ede9p+1, 0x1.6f5c28f5c28f6p+4 }
        };

        const auto actual = getDefaultModeValues (createMixedDefaultModeSequence());
        REQUIRE_EQ (actual.size(), std::size (expected));

        auto isNear = [] (double v1, double v2) { return std::abs (v1 - v2) < 1.0e-9; };
        int numErrors = 0;

        for (size_t i = 0; i < actual.size(); ++i)
        {
            const auto& a = actual[i];
            const auto& e = expected[i];

            if (a.bars != e.bars || ! isNear (a.time, e.time) || ! isNear (a.beats, e.beats)
                || ! isNear (a.ppq, e.ppq) || ! isNear (a.ppqOfBarStart, e.ppqOfBarStart)
                || ! isNear (a.timeOfBarStart, e.timeOfBarStart) || ! isNear (a.timeOneBarOn, e.timeOneBarOn)
                || ! isNear (a.timeFromPPQ, e.timeFromPPQ))
            {
                INFO ("Position " << i);
                ++numErrors;
            }
        }

        CHECK_EQ (numErrors, 0);
    }
}

} // namespace tracktion::inline core
#endif //TRACKTION_UNIT_TESTS_TIME


//==============================================================================
//==============================================================================
#if TRACKTION_BENCHMARKS && CORE_BENCHMARKS_TEMPO

namespace tracktion::inline engine {

//==============================================================================
//==============================================================================
class TempoBenchmarks   : public juce::UnitTest
{
public:
    TempoBenchmarks()
        : juce::UnitTest ("Tempo", "tracktion_benchmarks")
    {}

    void runTest() override
    {
        beginTest ("Benchmark: Tempo conversion");
        {
            benchmarkSequence (0.0f);
            benchmarkSequence (-1.0f);
            benchmarkSequence (1.0f);
            benchmarkSequence (-0.5f);
            benchmarkSequence (0.5f);
        }
    }

    void benchmarkSequence (float curve)
    {
        // Create a sequence of T tempos and time sigs over N beats
        // Convert from beats to time:
        //  - At the first minute
        //  - The last minute
        //  - Randomly throughout

        constexpr int numIterations = 100;
        constexpr int numBeats = 100;
        constexpr int numConversions = 10'000;
        juce::Random r (4200);

        using choc::text::replace;
        Benchmark bm1 (createBenchmarkDescription ("Tempo Sequence", replace ("Create sequence 4/4, curve = CCC", "CCC", std::to_string (curve)), "100 tempos, every beat"));
        Benchmark bm2 (createBenchmarkDescription ("Tempo Sequence", "Convert 10,000", replace ("100,000, first quarter beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));
        Benchmark bm3 (createBenchmarkDescription ("Tempo Sequence", "Convert 10,000", replace ("100,000, last quarter beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));
        Benchmark bm4 (createBenchmarkDescription ("Tempo Sequence", "Convert 10,000", replace ("100,000, random beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));

        // Create the tempos first as we don't want to profile that
        std::vector<tempo::TempoChange> tempos;

        for (int b = 0; b < numBeats; ++b)
            tempos.push_back ({ BeatPosition::fromBeats (b), (double) r.nextInt ({ 60, 180 }), 0.0f });

        for (int i = 0; i < numIterations; ++i)
        {
            // Create a copy outside of the profile loop
            auto tempTempos = tempos;
            std::vector<tempo::TimeSigChange> timeSigs {{ BeatPosition(), 4, 4, false }};

            // Create the sequence
            bm1.start();
            tempo::Sequence seq (std::move (tempTempos), timeSigs,
                                 tempo::LengthOfOneBeat::dependsOnTimeSignature);
            bm1.stop();

            // Profile the first 25 beats
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt (numBeats / 4));

                bm2.start();
                [[ maybe_unused ]] const volatile auto time = seq.toTime (b);
                bm2.stop();
            }

            // Profile the last 25 beats
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt ({ (numBeats / 4) * 3, numBeats }));

                bm3.start();
                [[ maybe_unused ]] const volatile auto time = seq.toTime (b);
                bm3.stop();
            }

            // Profile the whole range
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt (numBeats));

                bm4.start();
                [[ maybe_unused ]] const volatile auto time = seq.toTime (b);
                bm4.stop();
            }
        }

        for (auto bm : { &bm1, &bm2, &bm3, &bm4 })
            BenchmarkList::getInstance().addResult (bm->getResult());
    }

    void benchmarkPosition (float curve)
    {
        // Create a sequence of T tempos and time sigs over N beats
        // Convert from beats to time:
        //  - At the first minute
        //  - The last minute
        //  - Randomly throughout

        constexpr int numIterations = 100;
        constexpr int numBeats = 100;
        constexpr int numConversions = 10'000;
        juce::Random r (4200);

        using choc::text::replace;
        Benchmark bm1 (createBenchmarkDescription ("Tempo Position", replace ("Create sequence 4/4, curve = CCC", "CCC", std::to_string (curve)), "100 tempos, every beat"));
        Benchmark bm2 (createBenchmarkDescription ("Tempo Position", "Convert 10,000", replace ("100,000, first quarter beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));
        Benchmark bm3 (createBenchmarkDescription ("Tempo Position", "Convert 10,000", replace ("100,000, last quarter beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));
        Benchmark bm4 (createBenchmarkDescription ("Tempo Position", "Convert 10,000", replace ("100,000, random beats (4/4, curve = CCC)", "CCC", std::to_string (curve))));

        // Create the tempos first as we don't want to profile that
        std::vector<tempo::TempoChange> tempos;

        for (int b = 0; b < numBeats; ++b)
            tempos.push_back ({ BeatPosition::fromBeats (b), (double) r.nextInt ({ 60, 180 }), 0.0f });

        const tempo::Sequence seq (std::move (tempos), {{ BeatPosition(), 4, 4, false }},
                                   tempo::LengthOfOneBeat::dependsOnTimeSignature);

        for (int i = 0; i < numIterations; ++i)
        {
            // Create the Position
            bm1.start();
            tempo::Sequence::Position pos (seq);
            bm1.stop();

            // Profile the first 25 beats
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt (numBeats / 4));

                bm2.start();
                pos.set (b);
                [[ maybe_unused ]] const volatile auto time = pos.getTime();
                bm2.stop();
            }

            // Profile the last 25 beats
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt ({ (numBeats / 4) * 3, numBeats }));

                bm3.start();
                pos.set (b);
                [[ maybe_unused ]] const volatile auto time = pos.getTime();
                bm3.stop();
            }

            // Profile the whole range
            for (int c = 0; c < numConversions; ++c)
            {
                const auto b = BeatPosition::fromBeats (r.nextInt (numBeats));

                bm4.start();
                pos.set (b);
                [[ maybe_unused ]] const volatile auto time = pos.getTime();
                bm4.stop();
            }
        }

        for (auto bm : { &bm1, &bm2, &bm3, &bm4 })
            BenchmarkList::getInstance().addResult (bm->getResult());
    }
};

static TempoBenchmarks tempoBenchmarks;

} // namespace tracktion::inline engine

#endif //TRACKTION_BENCHMARKS
