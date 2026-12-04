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
