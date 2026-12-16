/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#pragma once

#include <cassert>
#include <algorithm>
#include <vector>

#include "tracktion_Time.h"
#include "tracktion_TimeRange.h"
#include "tracktion_Bezier.h"

namespace tracktion::inline core {

//==============================================================================
//==============================================================================
namespace tempo
{
    //==============================================================================
    /** Represents a number of bars and then beats in that bar. */
    struct BarsAndBeats
    {
        int bars = 0;               /**< The number of whole bars. */
        BeatDuration beats = {};    /**< The number of beats in the current bar. */
        int numerator = 0;          /**< The number of beats in the current bar. */

        /** Returns the number bars elapsed. */
        double getTotalBars() const;

        /** Returns the number of whole beats. */
        int getWholeBeats() const;

        /** Returns the number of fractional beats. */
        BeatDuration getFractionalBeats() const;
    };

    /** Holds a time signature. */
    struct TimeSignature
    {
        int numerator = 0;      /**< The numerator part of the signature. */
        int denominator = 0;    /**< The denominator part of the signature. */
    };

    /** Represents a musical key. */
    struct Key
    {
        int pitch = 60;                 /**< The pitch in MIDI note number (0, 127). */
        int scale = 0;                  /**< The scale. */
    };

    /** A strong typedef for BPM values. */
    struct BeatsPerMinute { double v = 0.0; };

    /** A strong typedef for beats-per-second values. */
    struct BeatsPerSecond { double v = 0.0; };

    /** A strong typedef for seconds-per-beat values. */
    struct SecondsPerBeat { double v = 0.0; };


    //==============================================================================
    //==============================================================================
    /** Represents a change in tempo at a specific beat. */
    struct TempoChange
    {
        BeatPosition startBeat; /**< The position of the change. */
        double bpm;             /**< The tempo of the change in beats per minute. */
        float curve;            /**< The curve of the change. 0 is a straight line +- < 0.5 are bezier curves. */
    };

    //==============================================================================
    /** Represents a change in time signature at a specific beat.
        A change of numerator or denominator always starts a new bar, so one that isn't on
        a barline cuts the bar before it short.
    */
    struct TimeSigChange
    {
        BeatPosition startBeat;      /**< The position of the change. */
        int numerator;               /**< The numerator of the time signature. */
        int denominator;             /**< The denominator of the time signature. */
        bool triplets;               /**< Whether the time signature represents triplets. */
    };

    //==============================================================================
    /** Represents a change in key at a specific beat. */
    struct KeyChange
    {
        BeatPosition startBeat;         /**< The position of the change. */
        Key key;                        /**< The key at this position. */
    };

    //==============================================================================
    /** Used to determine the length of a beat in beat <-> time conversions. */
    enum class LengthOfOneBeat
    {
        dependsOnTimeSignature, /**< Signifies that the length (in seconds) of one "beat" at
                                     any point in an edit is considered to be the length of one division in the current
                                     bar's time signature.
                                     So for example at 120BPM, in a bar of 4/4, one beat would be the length of a
                                     quarter-note (0.5s), but in a bar of 4/8, one beat would be the length of an
                                     eighth-note (0.25s) */
        isAlwaysACrotchet       /**< Signifies the length of one beat always depends only the current BPM at that
                                     point in the edit, so where the BPM = 120, one beat is always 0.5s, regardless of
                                     the time-sig. E.g. a beat in 7/8 is the same length as one in 7/4.
                                     A bar is still numerator divisions of the time signature long (so a bar of 7/8
                                     is 3.5 beats), BarsAndBeats::beats counts those divisions and PPQ counts
                                     quarter notes, as in the other mode. */
    };

    //==============================================================================
    /**
        Represents a tempo map with at least one TempoChange and TimeSigChange.
        Once constructed, this can be used to convert between time and beats.
    */
    struct Sequence
    {
        struct Section;

        //==============================================================================
        /** Creates a Sequence for at least one TempoChange and at least one TimeSigChange. */
        Sequence (std::vector<TempoChange>, std::vector<TimeSigChange>,
                  LengthOfOneBeat);

        /** Creates a Sequence for at least one TempoChange and at least one TimeSigChange
            and an optional number of KeyChange[s].
        */
        Sequence (std::vector<TempoChange>, std::vector<TimeSigChange>, std::vector<KeyChange>,
                  LengthOfOneBeat);

        /** Copies another Sequence. */
        Sequence (const Sequence&);

        /** Move constructor. */
        Sequence (Sequence&&);

        /** Copies another Sequence. */
        Sequence& operator= (const Sequence&);

        /** Moves another Sequence. */
        Sequence& operator= (Sequence&&);

        //==============================================================================
        /** Converts a time to a number of beats. */
        BeatPosition toBeats (TimePosition) const;

        /** Converts a number of BarsAndBeats to a position. */
        BeatPosition toBeats (BarsAndBeats) const;

        /** Converts a number of beats a time. */
        TimePosition toTime (BeatPosition) const;

        /** Converts a number of BarsAndBeats to a position. */
        TimePosition toTime (BarsAndBeats) const;

        /** Converts a time to a number of BarsAndBeats. */
        BarsAndBeats toBarsAndBeats (TimePosition) const;

        //==============================================================================
        /** Returns the tempo at a position. */
        double getBpmAt (TimePosition) const;

        /** Returns the number of beats per second at a position. */
        BeatsPerSecond getBeatsPerSecondAt (TimePosition) const;

        /** Returns the key at a position. */
        Key getKeyAt (TimePosition) const;

        /** Returns the TimeSignature at a position. */
        TimeSignature getTimeSignatureAt (TimePosition) const;

        /** Returns a unique hash of this sequence. */
        size_t hash() const;

        //==============================================================================
        //==============================================================================
        /** A Sequence::Position is an iterator through a Sequence.
            You can set the position in time or beats and then use it to convert between
            times and beats much faster than a plain Sequence.

            N.B. This is optomised for setting a time, adding time and then converting that
            to beats. The other set/add operations are provided for convenience but will
            be slower to execute.
        */
        struct Position
        {
            //==============================================================================
            /** Creates a Position from a sequence.
                N.B. the Position keeps a reference to the Sequence so this must live longer
                than the Position.
            */
            Position (const Sequence&);

            /** Creates a copy of another Position. */
            Position (const Position&);

            //==============================================================================
            /** Returns the current time of the Position. */
            TimePosition getTime() const                                { return time; }

            /** Returns the current beats of the Position. */
            BeatPosition getBeats() const;

            /** Returns the current bars and beats of the Position. @see BarsAndBeats */
            BarsAndBeats getBarsBeats() const;

            /** Returns the current tempo of the Position. */
            double getTempo() const;

            /** Returns the current TimeSignature of the Position. */
            TimeSignature getTimeSignature() const;

            /** Returns the Key of the Position. */
            Key getKey() const;

            //==============================================================================
            /** Sets the Position to a new time. */
            void set (TimePosition);

            /** Sets the Position to a new number of beats. */
            TimePosition set (BeatPosition);

            /** Sets the Position to a new number of bars and beats. */
            TimePosition set (BarsAndBeats);

            /** Increments the position by a time duration. */
            TimePosition add (TimeDuration);

            /** Increments the position by a number of beats. */
            TimePosition add (BeatDuration);

            /** Increments the position by a number of bars, keeping the number of beats into the bar.
                If the new bar is too short for that, the position carries on in to the next one.
            */
            TimePosition addBars (int bars);

            /** Moves the position to the next change.
                @returns true if the position was actually changed.
            */
            bool next();

            //==============================================================================
            /** Returns the time of the next change.
                You an use this to chunk processing in order to avoid an audio block
                straddling a change. If there are no more changes in the future this will
                return the time of the last one in the sequence (which may be in the past).
            */
            TimePosition getTimeOfNextChange() const;

            /** Returns the time of the next change.
                You an use this to chunk processing in order to avoid an audio block
                straddling a change. If there are no more changes in the future this will
                return the time of the last one in the sequence (which may be in the past).
            */
            BeatPosition getBeatOfNextChange() const;

            //==============================================================================
            /** Sets the position to a PPQ. */
            void setPPQTime (double ppq);

            /** Returns the position as a PPQ time. */
            double getPPQTime() const noexcept;

            /** Returns the PPQ start time of the bar the position is in. */
            double getPPQTimeOfBarStart() const noexcept;

        private:
            const Sequence& sequence;
            TimePosition time;
            size_t index = 0;
        };

    private:
        std::vector<Section> sections;
        size_t hashCode = 0;

        static double calcCurveBpm (double beat, const TempoChange, const TempoChange);
    };
}

/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatPosition operator* (TimePosition t, tempo::BeatsPerSecond bps)    { return BeatPosition::fromBeats (t.inSeconds() * bps.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatDuration operator* (TimeDuration t, tempo::BeatsPerSecond bps)    { return BeatDuration::fromBeats (t.inSeconds() * bps.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatPosition operator* (tempo::BeatsPerSecond bps, TimePosition t)    { return BeatPosition::fromBeats (t.inSeconds() * bps.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatDuration operator* (tempo::BeatsPerSecond bps, TimeDuration t)    { return BeatDuration::fromBeats (t.inSeconds() * bps.v); }

/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatPosition operator* (TimePosition t, tempo::BeatsPerMinute bpm)    { return BeatPosition::fromBeats (t.inSeconds() / 60.0 * bpm.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatDuration operator* (TimeDuration t, tempo::BeatsPerMinute bpm)    { return BeatDuration::fromBeats (t.inSeconds() / 60.0 * bpm.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatPosition operator* (tempo::BeatsPerMinute bpm, TimePosition t)    { return BeatPosition::fromBeats (t.inSeconds() / 60.0 * bpm.v); }
/** Converts time to beats. */
[[ nodiscard ]] constexpr BeatDuration operator* (tempo::BeatsPerMinute bpm, TimeDuration t)    { return BeatDuration::fromBeats (t.inSeconds() / 60.0 * bpm.v); }

/** Converts beats to time. */
[[ nodiscard ]] constexpr TimePosition operator* (BeatPosition t, tempo::SecondsPerBeat spb)    { return TimePosition::fromSeconds (t.inBeats() * spb.v); }
/** Converts beats to time. */
[[ nodiscard ]] constexpr TimeDuration operator* (BeatDuration t, tempo::SecondsPerBeat spb)    { return TimeDuration::fromSeconds (t.inBeats() * spb.v); }
/** Converts beats to time. */
[[ nodiscard ]] constexpr TimePosition operator* (tempo::SecondsPerBeat spb, BeatPosition t)    { return TimePosition::fromSeconds (t.inBeats() * spb.v); }
/** Converts beats to time. */
[[ nodiscard ]] constexpr TimeDuration operator* (tempo::SecondsPerBeat spb, BeatDuration t)    { return TimeDuration::fromSeconds (t.inBeats() * spb.v); }

/** Converts a SecondsPerBeat to BeatsPerSecond. */
[[ nodiscard ]] constexpr tempo::BeatsPerSecond operator/ (double t, tempo::SecondsPerBeat spb) { return { t / spb.v }; }
/** Converts a BeatsPerSecond to SecondsPerBeat. */
[[ nodiscard ]] constexpr tempo::SecondsPerBeat operator/ (double t, tempo::BeatsPerSecond bps) { return { t / bps.v }; }

/** Compares two Keys. */
[[ nodiscard ]] constexpr bool operator== (tempo::Key k1, tempo::Key k2) { return k1.pitch == k2.pitch && k1.scale == k2.scale; }
/** Compares two Keys. */
[[ nodiscard ]] constexpr bool operator!= (tempo::Key k1, tempo::Key k2) { return ! (k1 == k2); }

/** Converts a BeatRange to a TimeRange. */
[[ nodiscard ]] TimeRange toTime (const tempo::Sequence&, BeatRange);

/** Converts a TimeRange to a BeatRange. */
[[ nodiscard ]] BeatRange toBeats (const tempo::Sequence&, TimeRange);


//==============================================================================
//        _        _           _  _
//     __| |  ___ | |_   __ _ (_)| | ___
//    / _` | / _ \| __| / _` || || |/ __|
//   | (_| ||  __/| |_ | (_| || || |\__ \ _  _  _
//    \__,_| \___| \__| \__,_||_||_||___/(_)(_)(_)
//
//   Code beyond this point is implementation detail...
//
//==============================================================================

inline TimeRange toTime (const tempo::Sequence& seq, BeatRange range)
{
    return { seq.toTime (range.getStart()),
             seq.toTime (range.getEnd()) };
}

inline BeatRange toBeats (const tempo::Sequence& seq, TimeRange range)
{
    return { seq.toBeats (range.getStart()),
             seq.toBeats (range.getEnd()) };
}


namespace tempo
{

inline double BarsAndBeats::getTotalBars() const                { return bars + (beats.inBeats() / numerator); }
inline int BarsAndBeats::getWholeBeats() const                  { return (int) std::floor (beats.inBeats()); }
inline BeatDuration BarsAndBeats::getFractionalBeats() const    { return BeatDuration::fromBeats (beats.inBeats() - std::floor (beats.inBeats())); }

//==============================================================================
//==============================================================================
struct Sequence::Section
{
    double bpm;
    TimePosition startTime;
    BeatPosition startBeat;
    SecondsPerBeat secondsPerBeat;
    BeatsPerSecond beatsPerSecond;
    double ppqAtStart;
    TimePosition timeOfFirstBar;
    BeatDuration beatsUntilFirstBar;
    int barNumberOfFirstBar, numerator, denominator;
    double beatsPerDivision;    // The beats in one division of the time signature: 1 if LengthOfOneBeat::dependsOnTimeSignature
    bool triplets;
    Key key;
};

namespace details
{
    /** The number of beats in a bar of a section. */
    inline double getBeatsPerBar (const Sequence::Section& it)
    {
        return it.numerator * it.beatsPerDivision;
    }

    /** Converts a number of beats in a section to quarter notes. */
    inline double toPPQ (const Sequence::Section& it, double beats)
    {
        return 4.0 * (beats / it.beatsPerDivision) / it.denominator;
    }

    /** Returns the bars and beats of a time in a section. */
    inline BarsAndBeats toBarsAndBeats (const Sequence::Section& it, TimePosition time)
    {
        const auto beatsSinceFirstBar = ((time - it.timeOfFirstBar) * it.beatsPerSecond).inBeats();
        const auto beatsPerBar = getBeatsPerBar (it);
        const auto bars = it.barNumberOfFirstBar + (int) std::floor (beatsSinceFirstBar / beatsPerBar);

        if (beatsSinceFirstBar < 0)
            return { bars,
                     BeatDuration::fromBeats (std::fmod (std::fmod (beatsSinceFirstBar, beatsPerBar) + beatsPerBar, beatsPerBar) / it.beatsPerDivision),
                     it.numerator };

        return { bars,
                 BeatDuration::fromBeats (std::fmod (beatsSinceFirstBar, beatsPerBar) / it.beatsPerDivision),
                 it.numerator };
    }

    inline BeatPosition toBeats (const std::vector<Sequence::Section>& sections, TimePosition time)
    {
        for (int i = (int) sections.size(); --i > 0;)
        {
            auto& it = sections[(size_t) i];

            if (it.startTime <= time)
                return it.startBeat + (time - it.startTime) * it.beatsPerSecond;
        }

        auto& it = sections[0];
        return it.startBeat + ((time - it.startTime) * it.beatsPerSecond);
    }

    inline TimePosition toTime (const std::vector<Sequence::Section>& sections, BeatPosition beats)
    {
        for (int i = (int) sections.size(); --i >= 0;)
        {
            auto& it = sections[(size_t) i];

            if (toPosition (beats - it.startBeat) >= BeatPosition())
                return it.startTime + it.secondsPerBeat * (beats - it.startBeat);
        }

        auto& it = sections[0];
        return it.startTime + it.secondsPerBeat * (beats - it.startBeat);
    }

    inline TimePosition toTime (const std::vector<Sequence::Section>& sections, BarsAndBeats barsBeats)
    {
        for (int i = (int) sections.size(); --i >= 0;)
        {
            const auto& it = sections[(size_t) i];

            if (it.barNumberOfFirstBar <= barsBeats.bars || i == 0)
                return toTime (sections,
                               it.startBeat + it.beatsUntilFirstBar
                                + BeatDuration::fromBeats (((barsBeats.bars - it.barNumberOfFirstBar) * it.numerator) * it.beatsPerDivision)
                                + BeatDuration::fromBeats (barsBeats.beats.inBeats() * it.beatsPerDivision));
        }

        return {};
    }

    inline BarsAndBeats toBarsAndBeats (const std::vector<Sequence::Section>& sections, TimePosition time)
    {
        for (int i = (int) sections.size(); --i >= 0;)
        {
            auto& it = sections[(size_t) i];

            if (it.startTime <= time || i == 0)
                return toBarsAndBeats (it, time);
        }

        return { 0, {} };
    }
}

//==============================================================================
//==============================================================================
inline double Sequence::calcCurveBpm (double beat, const TempoChange t1, const TempoChange t2)
{
    const auto b1 = t1.startBeat.inBeats();
    const auto b2 = t2.startBeat.inBeats();
    const auto bpm1 = t1.bpm;
    const auto bpm2 = t2.bpm;
    const auto c = t1.curve;

    const auto [x, y] = getBezierPoint (b1, bpm1, b2, bpm2, c);

    if (c >= -0.5 && c <= 0.5)
        return getBezierYFromX (beat,
                                b1, bpm1, x, y, b2, bpm2);

    double x1end = 0;
    double x2end = 0;
    double y1end = 0;
    double y2end = 0;

    getBezierEnds (b1, bpm1, b2, bpm2, c,
                   x1end, y1end, x2end, y2end);

    if (beat >= b1 && beat <= x1end)
        return y1end;

    if (beat >= x2end && beat <= b2)
        return y2end;

    return getBezierYFromX (beat, x1end, y1end, x, y, x2end, y2end);
}

//==============================================================================
//==============================================================================
inline Sequence::Sequence (std::vector<TempoChange> tempos, std::vector<TimeSigChange> timeSigs,
                           LengthOfOneBeat lengthOfOneBeat)
    : Sequence (std::move (tempos), std::move (timeSigs), {}, lengthOfOneBeat)
{
}

inline Sequence::Sequence (std::vector<TempoChange> tempos, std::vector<TimeSigChange> timeSigs, std::vector<KeyChange> keys,
                           LengthOfOneBeat lengthOfOneBeat)
{
    if (keys.empty())
        keys.push_back ({});

    assert (tempos.size() > 0 && timeSigs.size() > 0);
    assert (tempos[0].startBeat == BeatPosition());
    assert (timeSigs[0].startBeat == BeatPosition());
    assert (keys[0].startBeat == BeatPosition());

    // A time signature with no beats or no note value has no bar length
    for (auto& timeSig : timeSigs)
    {
        timeSig.numerator = std::max (1, timeSig.numerator);
        timeSig.denominator = std::max (1, timeSig.denominator);
    }

    // Find the beats with changes
    std::vector<BeatPosition> beatsWithChanges;
    beatsWithChanges.reserve (tempos.size() + timeSigs.size() + keys.size());

    for (const auto& tempo : tempos)
    {
        beatsWithChanges.push_back (tempo.startBeat);

        hash_combine (hashCode, tempo.startBeat.inBeats());
        hash_combine (hashCode, tempo.bpm);
        hash_combine (hashCode, tempo.curve);
    }

    for (const auto& timeSig : timeSigs)
    {
        beatsWithChanges.push_back (timeSig.startBeat);

        hash_combine (hashCode, timeSig.startBeat.inBeats());
        hash_combine (hashCode, timeSig.numerator);
        hash_combine (hashCode, timeSig.denominator);
        hash_combine (hashCode, timeSig.triplets);
    }

    for (const auto& keyChange : keys)
    {
        beatsWithChanges.push_back (keyChange.startBeat);

        hash_combine (hashCode, keyChange.startBeat.inBeats());
        hash_combine (hashCode, keyChange.key.pitch);
        hash_combine (hashCode, keyChange.key.scale);
    }

    std::sort (beatsWithChanges.begin(), beatsWithChanges.end());
    beatsWithChanges.erase (std::unique (beatsWithChanges.begin(), beatsWithChanges.end()),
                            beatsWithChanges.end());

    // Build the sections
    TimePosition time;
    BeatPosition beatNum;
    double ppq          = 0.0;
    size_t timeSigIdx   = 0;
    size_t tempoIdx     = 0;
    size_t keyIdx       = 0;

    auto currTempo   = tempos[tempoIdx++];
    auto currTimeSig = timeSigs[timeSigIdx++];
    auto currKey     = keys[keyIdx++];

    // The barline the current time signature counts its bars from
    BeatPosition timeSigBarline;
    int timeSigBarNumber = 0;

    const bool useDenominator = lengthOfOneBeat == LengthOfOneBeat::dependsOnTimeSignature;

    // Leaves the default mode's hash as it was
    if (! useDenominator)
        hash_combine (hashCode, lengthOfOneBeat);

    auto getBeatsPerDivision = [&] (const TimeSigChange& timeSig)
    {
        return useDenominator ? 1.0 : 4.0 / timeSig.denominator;
    };

    auto getNumBarsUntil = [&] (BeatPosition beat)
    {
        return (int) std::ceil ((beat - timeSigBarline).inBeats() / (currTimeSig.numerator * getBeatsPerDivision (currTimeSig)) - 1.0e-5);
    };

    for (size_t i = 0; i < beatsWithChanges.size(); ++i)
    {
        const auto currentBeat = beatsWithChanges[i];
        assert (std::abs ((currentBeat - beatNum).inBeats()) < 0.001);

        while (tempoIdx < tempos.size() && tempos[tempoIdx].startBeat == currentBeat)
            currTempo = tempos[tempoIdx++];

        if (timeSigIdx < timeSigs.size() && timeSigs[timeSigIdx].startBeat == currentBeat)
        {
            const auto& newTimeSig = timeSigs[timeSigIdx++];

            if (newTimeSig.numerator != currTimeSig.numerator || newTimeSig.denominator != currTimeSig.denominator)
            {
                timeSigBarNumber += getNumBarsUntil (currentBeat);
                timeSigBarline = currentBeat;
            }

            currTimeSig = newTimeSig;
        }

        if (keyIdx < keys.size() && keys[keyIdx].startBeat == currentBeat)
            currKey = keys[keyIdx++];

        const bool nextTempoValid = tempoIdx < tempos.size();
        double bpm = nextTempoValid ? calcCurveBpm (currTempo.startBeat.inBeats(), currTempo, tempos[tempoIdx])
                                    : currTempo.bpm;

        int numSubdivisions = 1;

        if (nextTempoValid && (currTempo.curve != -1.0f && currTempo.curve != 1.0f))
            numSubdivisions = static_cast<int> (std::clamp (4.0 * (tempos[tempoIdx].startBeat - currentBeat).inBeats(), 1.0, 100.0));

        const auto numBeats = BeatDuration::fromBeats ((i < beatsWithChanges.size() - 1)
                                                            ? ((beatsWithChanges[i + 1] - currentBeat).inBeats() / (double) numSubdivisions)
                                                            : 1.0e6);

        for (int k = 0; k < numSubdivisions; ++k)
        {
            Section it;

            it.bpm              = bpm;
            it.numerator        = currTimeSig.numerator;
            it.denominator      = currTimeSig.denominator;
            it.beatsPerDivision = getBeatsPerDivision (currTimeSig);
            it.triplets         = currTimeSig.triplets;
            it.startTime        = time;
            it.startBeat        = beatNum;

            it.secondsPerBeat   = SecondsPerBeat { useDenominator ? (240.0 / (bpm * it.denominator))
                                                                  : (60.0 / bpm) };
            it.beatsPerSecond   = 1.0 / it.secondsPerBeat;

            it.ppqAtStart = ppq;
            ppq += details::toPPQ (it, numBeats.inBeats());

            it.key              = currKey.key;

            const auto numBarsUntilFirstBar = getNumBarsUntil (it.startBeat);
            it.barNumberOfFirstBar = timeSigBarNumber + numBarsUntilFirstBar;
            it.beatsUntilFirstBar = timeSigBarline + BeatDuration::fromBeats ((numBarsUntilFirstBar * it.numerator) * it.beatsPerDivision) - it.startBeat;
            it.timeOfFirstBar = time + it.beatsUntilFirstBar * it.secondsPerBeat;

            sections.push_back (it);

            time = time + numBeats * it.secondsPerBeat;
            beatNum = beatNum + numBeats;

            bpm = nextTempoValid ? calcCurveBpm (beatNum.inBeats(), currTempo, tempos[tempoIdx])
                                 : currTempo.bpm;
        }
    }
}

inline Sequence::Sequence (const Sequence& o)
    : sections (o.sections), hashCode (o.hashCode)
{
    assert (sections.size() > 0);
}

inline Sequence::Sequence (Sequence&& o)
    : sections (std::move (o.sections)), hashCode (o.hashCode)
{
    assert (sections.size() > 0);
}

inline Sequence& Sequence::operator= (const Sequence& o)
{
    sections = o.sections;
    assert (sections.size() > 0);
    hashCode = o.hashCode;
    return *this;
}

inline Sequence& Sequence::operator= (Sequence&& o)
{
    sections = std::move (o.sections);
    assert (sections.size() > 0);
    hashCode = o.hashCode;
    return *this;
}

//==============================================================================
inline BeatPosition Sequence::toBeats (TimePosition time) const
{
    return details::toBeats (sections, time);
}

inline BeatPosition Sequence::toBeats (BarsAndBeats barsAndBeats) const
{
    return toBeats (details::toTime (sections, barsAndBeats));
}

inline TimePosition Sequence::toTime (BeatPosition beats) const
{
    return details::toTime (sections, beats);
}

inline TimePosition Sequence::toTime (BarsAndBeats barsAndBeats) const
{
    return details::toTime (sections, barsAndBeats);
}

inline BarsAndBeats Sequence::toBarsAndBeats (TimePosition t) const
{
    return details::toBarsAndBeats (sections, t);
}

//==============================================================================
inline double Sequence::getBpmAt (TimePosition t) const
{
    for (int i = (int) sections.size(); --i >= 0;)
    {
        auto& it = sections[(size_t) i];

        if (it.startTime <= t || i == 0)
            return it.bpm;
    }

    assert(false);
    return 120.0;
}

inline Key Sequence::getKeyAt (TimePosition t) const
{
    for (int i = (int) sections.size(); --i >= 0;)
    {
        auto& it = sections[(size_t) i];

        if (it.startTime <= t || i == 0)
            return it.key;
    }

    assert(false);
    return {};
}

inline TimeSignature Sequence::getTimeSignatureAt (TimePosition t) const
{
    for (int i = (int) sections.size(); --i >= 0;)
    {
        auto& it = sections[(size_t) i];

        if (it.startTime <= t || i == 0)
            return { .numerator = it.numerator, .denominator = it.denominator };
    }

    assert(false);
    return {};
}

inline BeatsPerSecond Sequence::getBeatsPerSecondAt (TimePosition t) const
{
    for (int i = (int) sections.size(); --i >= 0;)
    {
        auto& it = sections[(size_t) i];

        if (it.startTime <= t || i == 0)
            return it.beatsPerSecond;
    }

    assert(false);
    return { 2.0 };
}

inline size_t Sequence::hash() const
{
    return hashCode;
}


//==============================================================================
//==============================================================================
inline Sequence::Position::Position (const Sequence& sequenceToUse)
    : sequence (sequenceToUse)
{
    assert (sequence.sections.size() > 0);
}

inline Sequence::Position::Position (const Position& o)
    : sequence (o.sequence)
{
    assert (sequence.sections.size() > 0);
}

inline BeatPosition Sequence::Position::getBeats() const
{
    const auto& it = sequence.sections[index];
    return it.startBeat + (time - it.startTime) * it.beatsPerSecond;
}

inline BarsAndBeats Sequence::Position::getBarsBeats() const
{
    return details::toBarsAndBeats (sequence.sections[index], time);
}

inline double Sequence::Position::getTempo() const
{
    return sequence.sections[index].bpm;
}

inline TimeSignature Sequence::Position::getTimeSignature() const
{
    auto& it = sequence.sections[index];
    return { it.numerator, it.denominator };
}

inline Key Sequence::Position::getKey() const
{
    auto& it = sequence.sections[index];
    return it.key;
}

//==============================================================================
inline void Sequence::Position::set (TimePosition t)
{
    const auto maxIndex = sequence.sections.size() - 1;

    if (index > maxIndex)
        index = maxIndex;

    // Walk both ways from the last section, as the Sequence may have been replaced since
    // (e.g. the tempo has changed) so it might be before or after t whatever the last time was
    while (index > 0 && sequence.sections[index].startTime > t)
        --index;

    while (index < maxIndex && sequence.sections[index + 1].startTime <= t)
        ++index;

    time = t;
}

inline TimePosition Sequence::Position::set (BeatPosition t)
{
    set (details::toTime (sequence.sections, t));
    return time;
}

inline TimePosition Sequence::Position::set (BarsAndBeats t)
{
    set (details::toTime (sequence.sections, t));
    return time;
}

inline TimePosition Sequence::Position::addBars (int bars)
{
    auto barsBeats = getBarsBeats();

    // Rounding can leave a position that was set to a barline just before it
    if (const auto nudged = details::toBarsAndBeats (sequence.sections, time + TimeDuration::fromSeconds (1.0e-7));
        nudged.bars != barsBeats.bars)
    {
        barsBeats = { nudged.bars, {}, nudged.numerator };
    }

    barsBeats.bars += bars;

    return set (barsBeats);
}

inline bool Sequence::Position::next()
{
    const auto maxIndex = sequence.sections.size() - 1;

    if (index == maxIndex)
        return false;

    time = sequence.sections[++index].startTime;
    return true;
}

inline TimePosition Sequence::Position::add (BeatDuration beats)
{
    if (beats > BeatDuration())
    {
        for (;;)
        {
            auto maxIndex = sequence.sections.size() - 1;
            const auto& it = sequence.sections[index];
            auto beatTime = it.secondsPerBeat * beats;

            if (index >= maxIndex
                || sequence.sections[index + 1].startTime > (time + beatTime))
            {
                time = time + beatTime;
                break;
            }

            ++index;
            auto nextStart = sequence.sections[index].startTime;
            beats = beats - (nextStart - time) * it.beatsPerSecond;
            time = nextStart;
        }
    }
    else
    {
        for (;;)
        {
            const auto& it = sequence.sections[index];
            const auto beatTime = it.secondsPerBeat * beats;

            if (index <= 0
                || sequence.sections[index].startTime <= (time + beatTime))
            {
                time = time + beatTime;
                break;
            }

            beats = beats + (time - it.startTime) * it.beatsPerSecond;
            time = sequence.sections[index].startTime;
            --index;
        }
    }

    return time;
}

inline TimePosition Sequence::Position::add (TimeDuration d)
{
    set (time + d);
    return time;
}

//==============================================================================
inline TimePosition Sequence::Position::getTimeOfNextChange() const
{
    assert (sequence.sections.size() > 0);
    const auto currentSectionTime = sequence.sections[index].startTime;

    for (auto i = index + 1; i < sequence.sections.size(); ++i)
        if (sequence.sections[i].startTime > currentSectionTime)
            return sequence.sections[i].startTime;

    return currentSectionTime;
}

inline BeatPosition Sequence::Position::getBeatOfNextChange() const
{
    assert (sequence.sections.size() > 0);
    const auto currentSectionBeat = sequence.sections[index].startBeat;

    for (auto i = index + 1; i < sequence.sections.size(); ++i)
        if (sequence.sections[i].startBeat > currentSectionBeat)
            return sequence.sections[i].startBeat;

    return currentSectionBeat;
}

//==============================================================================
inline void Sequence::Position::setPPQTime (double ppq)
{
    for (int i = (int) sequence.sections.size(); --i >= 0;)
    {
        index = (size_t) i;

        if (sequence.sections[index].ppqAtStart <= ppq)
            break;
    }

    const auto& it = sequence.sections[index];
    const auto beatsSinceStart = BeatPosition::fromBeats ((((ppq - it.ppqAtStart) * it.denominator) / 4.0) * it.beatsPerDivision);
    time = (beatsSinceStart * it.secondsPerBeat) + toDuration (it.startTime);
}

inline double Sequence::Position::getPPQTime() const noexcept
{
    const auto& it = sequence.sections[index];
    const auto beatsSinceStart = (time - it.startTime) * it.beatsPerSecond;

    return it.ppqAtStart + details::toPPQ (it, beatsSinceStart.inBeats());
}

inline double Sequence::Position::getPPQTimeOfBarStart() const noexcept
{
    for (int i = int (index) + 1; --i >= 0;)
    {
        const auto& it = sequence.sections[(size_t) i];
        const auto beatsSinceFirstBar = ((time - it.timeOfFirstBar) * it.beatsPerSecond).inBeats();

        if (beatsSinceFirstBar >= -it.beatsUntilFirstBar.inBeats() || i == 0)
        {
            const auto beatsPerBar = details::getBeatsPerBar (it);
            const double beatNumberOfLastBarSinceFirstBar = beatsPerBar * std::floor (beatsSinceFirstBar / beatsPerBar);

            return it.ppqAtStart + details::toPPQ (it, it.beatsUntilFirstBar.inBeats() + beatNumberOfLastBarSinceFirstBar);
        }
    }

    return 0.0;
}

} // namespace Tempo

} // namespace tracktion::inline core