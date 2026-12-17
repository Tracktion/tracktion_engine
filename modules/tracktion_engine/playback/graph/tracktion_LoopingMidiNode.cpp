/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#include "tracktion_MidiNodeHelpers.h"


namespace tracktion::inline engine {

//==============================================================================
using EditBeatPosition = double;
using ClipBeatPosition = double;
using SequenceBeatPosition = double;
using BlockBeatPosition = double;

using EditBeatDuration = double;
using ClipBeatDuration = double;
using BlockBeatDuration = double;

using EditBeatRange = juce::Range<double>;
using ClipBeatRange = juce::Range<double>;
using SequenceBeatRange = juce::Range<double>;
using BlockBeatRange = juce::Range<double>;

namespace chocMidiHelpers
{
    //==============================================================================
    struct PitchWheel
    {
        void addToBuffer (int channel, juce::Array<juce::MidiMessage>& dest) const
        {
            if (value)
                dest.add (juce::MidiMessage::pitchWheel (channel, static_cast<int> (*value)));
        }

        void update (uint32_t v)
        {
            value = v;
        }

    private:
        std::optional<uint32_t> value;
    };

    struct ControllerValues
    {
        void addToBuffer (int channel, juce::Array<juce::MidiMessage>& dest) const
        {
            std::for_each (std::begin (values), std::end (values),
                           [&, index = 0] (const auto& v) mutable
                           {
                               if (v)
                                   dest.add (juce::MidiMessage::controllerEvent (channel, index, *v));

                               ++index;
                           });
        }

        void update (int controller, uint8_t value)
        {
            values[controller] = value;
        }

    private:
        std::optional<uint8_t> values[128];
    };

    struct ProgramChange
    {
        void addToBuffer (int channel, double time, juce::Array<juce::MidiMessage>& dest) const
        {
            if (! value)
                return;

            if (bankLSB && bankMSB)
            {
                dest.add (juce::MidiMessage::controllerEvent (channel, 0x00, *bankMSB).withTimeStamp (time));
                dest.add (juce::MidiMessage::controllerEvent (channel, 0x20, *bankLSB).withTimeStamp (time));
            }

            dest.add (juce::MidiMessage::programChange (channel, *value).withTimeStamp (time));
        }

        // Returns true if this is a bank number change, and false otherwise.
        bool trySetBank (uint8_t controller, uint8_t v)
        {
            switch (controller)
            {
                case 0x00: bankMSB = v; return true;
                case 0x20: bankLSB = v; return true;
            }

            return false;
        }

        void setProgram (uint8_t v)
        {
            value = v;
        }

    private:
        std::optional<uint8_t> value, bankLSB, bankMSB;
    };

    struct ParameterNumberState
    {
        // If the effective parameter number has changed since the last time this function was called,
        // this will emit the current parameter in full (MSB and LSB).
        // This should be called before each data message (entry, increment, decrement: 0x06, 0x26, 0x60, 0x61)
        // to ensure that the data message operates on the correct parameter number.
        void sendIfNecessary (int channel, double time, juce::Array<juce::MidiMessage>& dest)
        {
            const auto newestMsb = newestKind == Kind::rpn ? newestRpnMsb : newestNrpnMsb;
            const auto newestLsb = newestKind == Kind::rpn ? newestRpnLsb : newestNrpnLsb;

            auto lastSent = std::tie (lastSentKind, lastSentMsb, lastSentLsb);
            const auto newest = std::tie (newestKind, newestMsb, newestLsb);

            if (lastSent == newest || ! newestMsb || ! newestLsb)
                return;

            dest.add (juce::MidiMessage::controllerEvent (channel, newestKind == Kind::rpn ? 0x65 : 0x63, *newestMsb).withTimeStamp (time));
            dest.add (juce::MidiMessage::controllerEvent (channel, newestKind == Kind::rpn ? 0x64 : 0x62, *newestLsb).withTimeStamp (time));

            lastSent = newest;
        }

        bool trySetProgramNumber (uint8_t controller, uint8_t value)
        {
            switch (controller)
            {
                case 0x65: newestRpnMsb  = value; newestKind = Kind::rpn;  return true;
                case 0x64: newestRpnLsb  = value; newestKind = Kind::rpn;  return true;
                case 0x63: newestNrpnMsb = value; newestKind = Kind::nrpn; return true;
                case 0x62: newestNrpnLsb = value; newestKind = Kind::nrpn; return true;
            }

            return false;
        }

    private:
        enum class Kind { rpn, nrpn };

        std::optional<uint8_t> newestRpnLsb, newestRpnMsb, newestNrpnLsb, newestNrpnMsb;
        std::optional<uint8_t> lastSentLsb, lastSentMsb;
        Kind lastSentKind = Kind::rpn, newestKind = Kind::rpn;
    };

    inline void createControllerUpdatesForTime (const choc::midi::Sequence& sequence,
                                                uint8_t channel, double time,
                                                juce::Array<juce::MidiMessage>& dest)
    {
        ProgramChange programChange;
        ControllerValues controllerValues;
        PitchWheel pitchWheel;
        ParameterNumberState parameterNumberState;

        for (const auto& event : sequence)
        {
            if (! event.message.isShortMessage())
                continue;

            const auto& mm = event.message;

            if (! (mm.getChannel1to16() == channel && event.timeStamp <= time))
                continue;

            if (mm.isController())
            {
                const auto num = mm.getControllerNumber();

                if (parameterNumberState.trySetProgramNumber (num, mm.getControllerValue()))
                    continue;

                if (programChange.trySetBank (num, mm.getControllerValue()))
                    continue;

                constexpr int passthroughs[] { 0x06, 0x26, 0x60, 0x61 };

                if (std::find (std::begin (passthroughs), std::end (passthroughs), num) != std::end (passthroughs))
                {
                    parameterNumberState.sendIfNecessary (channel, event.timeStamp, dest);
                    dest.add (toMidiMessage (event));
                }
                else
                {
                    controllerValues.update (num, mm.getControllerValue());
                }
            }
            else if (mm.isProgramChange())
            {
                programChange.setProgram (mm.getProgramChangeNumber());
            }
            else if (mm.isPitchWheel())
            {
                pitchWheel.update (mm.getPitchWheelValue());
            }
        }

        pitchWheel.addToBuffer (channel, dest);

        controllerValues.addToBuffer (channel, dest);

        // Also emits bank change messages if necessary.
        programChange.addToBuffer (channel, time, dest);

        // Set the parameter number to its final state.
        parameterNumberState.sendIfNecessary (channel, time, dest);
    }
}

//==============================================================================
//==============================================================================
namespace MidiHelpers
{
    /** Snips out a section of a sequence adding note on/off events for notes at the loop boundries. */
    inline juce::MidiMessageSequence createLoopSection (juce::MidiMessageSequence sourceSequence,
                                                        juce::Range<double> loopRange)
    {
        juce::MidiMessageSequence res;

        jassert (! loopRange.isEmpty());
        sourceSequence.updateMatchedPairs();

        for (int i = 0; i < sourceSequence.getNumEvents(); ++i)
        {
            if (auto meh = sourceSequence.getEventPointer (i))
            {
                if (meh->noteOffObject != nullptr
                    && meh->message.isNoteOn())
                {
                    juce::Range<double> noteRange (meh->message.getTimeStamp(),
                                                   meh->noteOffObject->message.getTimeStamp());

                    // Note before loop start
                    if (noteRange.getEnd() < loopRange.getStart())
                        continue;

                    // Past the end of the sequence
                    if (noteRange.getStart() >= loopRange.getEnd())
                        break;

                    // Crop note start to loop start
                    if (noteRange.getStart() < loopRange.getStart())
                        noteRange = noteRange.withStart (loopRange.getStart());

                    // Crop note end to loop end
                    if (noteRange.getEnd() > loopRange.getEnd())
                        noteRange = noteRange.withEnd (loopRange.getEnd());

                    // If the size of the note ends up as 0 don't add it.
                    // This can confuse some synths
                    if (noteRange.isEmpty())
                        continue;

                    res.addEvent ({ meh->message, noteRange.getStart() });
                    res.addEvent ({ meh->noteOffObject->message, noteRange.getEnd() });
                }
                else if (! meh->message.isNoteOff())
                {
                    if (meh->message.getTimeStamp() >= loopRange.getEnd())
                        break;

                    if (meh->message.getTimeStamp() < loopRange.getStart())
                        continue;

                    res.addEvent (meh->message);
                }
            }
        }

        res.updateMatchedPairs();
        res.sort();

        return res;
    }

    /** Snips out a section of a set of sequences adding note on/off events for notes at the loop boundries. */
    inline std::vector<juce::MidiMessageSequence> createLoopSection (const std::vector<juce::MidiMessageSequence>& sourceSequences,
                                                                     juce::Range<double> loopRange)
    {
        std::vector<juce::MidiMessageSequence> res;
        jassert (! loopRange.isEmpty());

        for (auto& seq : sourceSequences)
            res.push_back (createLoopSection (seq, loopRange));

        return res;
    }

    inline void applyQuantisationToSequence (const QuantisationType& q, juce::MidiMessageSequence& ms, bool canQuantiseNoteOffs)
    {
        if (! q.isEnabled())
            return;

        const bool quantiseNoteOffs = canQuantiseNoteOffs && q.isQuantisingNoteOffs();

        for (int i = ms.getNumEvents(); --i >= 0;)
        {
            auto* e = ms.getEventPointer (i);
            auto& m = e->message;

            if (m.isNoteOn())
            {
                const auto noteOnTime = (q.roundBeatToNearest (BeatPosition::fromBeats (m.getTimeStamp()))).inBeats();

                if (auto noteOff = e->noteOffObject)
                {
                    auto& mOff = noteOff->message;

                    if (quantiseNoteOffs)
                    {
                        auto noteOffTime = (q.roundBeatUp (BeatPosition::fromBeats (mOff.getTimeStamp()))).inBeats();

                        static constexpr double beatsToBumpUpBy = 1.0 / 512.0;

                        if (noteOffTime <= noteOnTime) // Don't want note on and off time the same
                            noteOffTime = q.roundBeatUp (BeatPosition::fromBeats (noteOnTime + beatsToBumpUpBy)).inBeats();

                        mOff.setTimeStamp (noteOffTime);
                    }
                    else
                    {
                        // nudge the note-up backwards just a bit to make sure the ordering is correct
                        mOff.setTimeStamp (noteOnTime + (mOff.getTimeStamp() - m.getTimeStamp()) - 0.00001);
                    }
                }

                m.setTimeStamp (noteOnTime);
            }
            else if (m.isNoteOff() && quantiseNoteOffs)
            {
                m.setTimeStamp ((q.roundBeatUp (BeatPosition::fromBeats (m.getTimeStamp()))).inBeats());
            }
        }
    }

    inline void applyGrooveToSequence (const GrooveTemplate& groove, float grooveStrength, juce::MidiMessageSequence& ms)
    {
        for (auto mh : ms)
        {
            auto& m = mh->message;

            if (m.isNoteOn() || m.isNoteOff())
                m.setTimeStamp (groove.beatsTimeToGroovyTime (BeatPosition::fromBeats (m.getTimeStamp()), grooveStrength).inBeats());
        }
    }

    inline choc::midi::Sequence& addSequence (choc::midi::Sequence& dest, const juce::MidiMessageSequence& src, double timeStampOffset)
    {
        for (auto meh : src)
        {
            dest.events.push_back ({ meh->message.getTimeStamp() + timeStampOffset,
                                     { meh->message.getRawData(), (size_t) meh->message.getRawDataSize() } });
        }

        return dest;
    }

    /** choc's Message::isNoteOn/isNoteOff read the velocity byte, which asserts for
        messages shorter than 3 bytes (e.g. program change, channel pressure), so the
        length has to be checked before them.
    */
    inline bool isNoteOn (const choc::midi::LongMessage& m)                 { return m.size() == 3 && m.isNoteOn(); }
    inline bool isNoteOff (const choc::midi::LongMessage& m)                { return m.size() == 3 && m.isNoteOff(); }

    inline void createNoteOffMap (std::vector<std::pair<size_t, size_t>>& noteOffMap,
                                  const choc::midi::Sequence& seq)
    {
        noteOffMap.clear();
        const auto seqLen = seq.events.size();

        for (size_t i = 0; i < seqLen; ++i)
        {
            const auto& m = seq.events[i].message;

            if (isNoteOn (m))
            {
                const auto note = m.getNoteNumber();
                const auto chan = m.getChannel0to15();

                for (size_t j = i + 1; j < seqLen; ++j)
                {
                    const auto& m2 = seq.events[j].message;

                    if (isNoteOff (m2)
                         && m2.getNoteNumber() == note
                         && m2.getChannel0to15() == chan)
                    {
                        noteOffMap.emplace_back (std::make_pair (i, j));
                        break;
                    }
                }
            }
        }
    }

    inline choc::midi::Sequence::Event* getNoteOff (size_t noteOnIndex,
                                                    choc::midi::Sequence& ms,
                                                    const std::vector<std::pair<size_t, size_t>>& noteOffMap)
    {
        auto found = std::find_if (noteOffMap.begin(), noteOffMap.end(),
                                   [noteOnIndex] (const auto& m) { return m.first == noteOnIndex; });

        if (found != noteOffMap.end())
            return &ms.events[found->second];

        return {};
    }

    inline const choc::midi::Sequence::Event* getNoteOff (size_t noteOnIndex,
                                                          const choc::midi::Sequence& ms,
                                                          const std::vector<std::pair<size_t, size_t>>& noteOffMap)
    {
        auto found = std::find_if (noteOffMap.begin(), noteOffMap.end(),
                                   [noteOnIndex] (const auto& m) { return m.first == noteOnIndex; });

        if (found != noteOffMap.end())
            return &ms.events[found->second];

        return {};
    }

    inline std::optional<size_t> getNoteOffIndex (size_t noteOnIndex,
                                                  const std::vector<std::pair<size_t, size_t>>& noteOffMap)
    {
        auto found = std::find_if (noteOffMap.begin(), noteOffMap.end(),
                                   [noteOnIndex] (const auto& m) { return m.first == noteOnIndex; });

        if (found != noteOffMap.end())
            return found->second;

        return {};
    }


    inline void applyQuantisationToSequence (const QuantisationType& q, bool canQuantiseNoteOffs,
                                             choc::midi::Sequence& ms, const std::vector<std::pair<size_t, size_t>>& noteOffMap)
    {
        if (! q.isEnabled())
            return;

        const bool quantiseNoteOffs = canQuantiseNoteOffs && q.isQuantisingNoteOffs();

        size_t index = ms.events.size();
        std::for_each (ms.events.rbegin(), ms.events.rend(),
                       [&] (auto& e)
                       {
                           --index;

                           const auto& m = e.message;

                           if (isNoteOn (m))
                           {
                               const auto noteOnTime = q.roundBeatToNearest (BeatPosition::fromBeats (e.timeStamp)).inBeats();

                               if (auto noteOff = getNoteOff (index, ms, noteOffMap))
                               {
                                   if (quantiseNoteOffs)
                                   {
                                       auto noteOffTime = (q.roundBeatUp (BeatPosition::fromBeats (noteOff->timeStamp))).inBeats();

                                       static constexpr double beatsToBumpUpBy = 1.0 / 512.0;

                                       if (noteOffTime <= noteOnTime) // Don't want note on and off time the same
                                           noteOffTime = q.roundBeatUp (BeatPosition::fromBeats (noteOnTime + beatsToBumpUpBy)).inBeats();

                                       noteOff->timeStamp = noteOffTime;
                                   }
                                   else
                                   {
                                       // nudge the note-up backwards just a bit to make sure the ordering is correct
                                       noteOff->timeStamp = (noteOnTime + (noteOff->timeStamp - e.timeStamp) - 0.00001);
                                   }
                               }

                               e.timeStamp = noteOnTime;
                           }
                           else if (quantiseNoteOffs && isNoteOff (m))
                           {
                               e.timeStamp = q.roundBeatUp (BeatPosition::fromBeats (e.timeStamp)).inBeats();
                           }
                       });
    }

    inline void applyGrooveToSequence (const GrooveTemplate& groove, float grooveStrength, choc::midi::Sequence& ms)
    {
        for (auto& e : ms)
            if (isNoteOn (e.message) || isNoteOff (e.message))
                e.timeStamp = groove.beatsTimeToGroovyTime (BeatPosition::fromBeats (e.timeStamp), grooveStrength).inBeats();
    }

    inline void createMessagesForTime (MidiMessageArray& destBuffer,
                                       const choc::midi::Sequence& sourceSequence,
                                       const std::vector<std::pair<size_t, size_t>>& noteOffMap,
                                       double time,
                                       juce::Range<int> channelNumbers,
                                       LiveClipLevel& clipLevel,
                                       bool useMPEChannelMode, MPESourceID midiSourceID,
                                       juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer)
    {
        if (useMPEChannelMode)
        {
            const auto indexOfTime = [&]() -> size_t
                                     {
                                         const auto numEvents = sourceSequence.events.size();

                                         for (size_t i = 0; i < numEvents; ++i)
                                             if (sourceSequence.events[i].timeStamp >= time)
                                                 return i;

                                         return {};
                                     }();

            controllerMessagesScratchBuffer.clearQuick();

            for (int i = channelNumbers.getStart(); i < channelNumbers.getEnd(); ++i)
                MPEStartTrimmer::reconstructExpression (controllerMessagesScratchBuffer, sourceSequence, indexOfTime, i);

            for (auto& m : controllerMessagesScratchBuffer)
                destBuffer.addMidiMessage (m, 0.0001, midiSourceID);
        }
        else
        {
            {
                controllerMessagesScratchBuffer.clearQuick();

                for (int i = channelNumbers.getStart(); i < channelNumbers.getEnd(); ++i)
                    chocMidiHelpers::createControllerUpdatesForTime (sourceSequence, (uint8_t) i, time, controllerMessagesScratchBuffer);

                // Some of these are timestamped with their position in the sequence, so put them
                // all at the start, in order, before the notes
                for (auto& m : controllerMessagesScratchBuffer)
                    destBuffer.addMidiMessage (m, 0.0, midiSourceID);
            }

            if (! clipLevel.isMute())
            {
                auto volScale = clipLevel.getGain();

                for (size_t i = 0; i < sourceSequence.events.size(); ++i)
                {
                    auto e = sourceSequence.events[i];
                    const auto& m = e.message;

                    if (! isNoteOn (m))
                        continue;

                    if (auto noteOffEvent = getNoteOff (i, sourceSequence, noteOffMap))
                    {
                        if (e.timeStamp >= time)
                            break;

                        // don't play very short notes or ones that have already finished
                        if (noteOffEvent->timeStamp > time + 0.0001)
                        {
                            auto data = m.data();
                            juce::MidiMessage m2 ((int) data[0], (int) data[1], (int) data[2], e.timeStamp);
                            m2.multiplyVelocity (volScale);

                            // give these a tiny offset to make sure they're played after the controller updates
                            destBuffer.addMidiMessage (m2, 0.0001, midiSourceID);
                        }
                    }
                }
            }
        }
    }

    inline ActiveNoteList getNotesOnAtTime (const choc::midi::Sequence& sourceSequence,
                                            const std::vector<std::pair<size_t, size_t>>& noteOffMap,
                                            double time,
                                            juce::Range<int> channelNumbers, LiveClipLevel& clipLevel)
    {
        ActiveNoteList noteList;

        if (clipLevel.isMute())
            return {};

        for (size_t i = 0; i < sourceSequence.events.size(); ++i)
        {
            const auto& e = sourceSequence.events[i];
            const auto& m = e.message;

            if (! isNoteOn (m))
                continue;

            if (! channelNumbers.contains ((int) m.getChannel1to16()))
                continue;

            if (auto noteOffEvent = getNoteOff (i, sourceSequence, noteOffMap))
            {
                if (e.timeStamp >= time)
                    break;

                // don't play very short notes or ones that have already finished
                if (noteOffEvent->timeStamp > time + 0.0001)
                    noteList.startNote ((int) m.getChannel1to16(), (int) m.getNoteNumber());
            }
        }

        return noteList;
    }

    inline void clipSequenceToRange (choc::midi::Sequence& sequence, const juce::Range<double> clipRange,
                                     std::vector<std::pair<size_t, size_t>>& noteOffMap)
    {
        if (clipRange.isEmpty())
            return;

        // Use a special number that won't be in use to signify an event to remove
        // We have to do it like this to avoid allocating a new sequence
        constexpr auto timeStampToRemoveFlag = std::numeric_limits<double>::lowest();

        // First adjust all the note times
        for (auto& m : sequence)
            if (isNoteOn (m.message) || isNoteOff (m.message))
                m.timeStamp = clipRange.clipValue (m.timeStamp);

        // Then change the timestamps of an zero or negative length notes
        for (int i = (int) sequence.events.size(); --i >= 0;)
        {
            auto index = static_cast<size_t> (i);
            const auto& e = sequence.events[index];
            const auto& m = e.message;

            if (! isNoteOn (m))
                continue;

            if (auto noteOffIndex = getNoteOffIndex (index, noteOffMap))
            {
                if (*noteOffIndex < index)
                    continue;

                const auto noteLength = sequence.events[*noteOffIndex].timeStamp - e.timeStamp;

                if (noteLength > 0.0)
                    continue;

                sequence.events[*noteOffIndex].timeStamp    = timeStampToRemoveFlag;
                sequence.events[index].timeStamp            = timeStampToRemoveFlag;
            }
        }

        // Finally, erase any events with the flagged timestamp
        sequence.events.erase (std::remove_if (sequence.events.begin(), sequence.events.end(),
                                               [timeStampToRemoveFlag] (const auto& e) { return juce::approximatelyEqual (e.timeStamp, timeStampToRemoveFlag); }),
                               sequence.events.end());
    }
}

//==============================================================================
//==============================================================================
class MidiGenerator
{
public:
    MidiGenerator() = default;
    virtual ~MidiGenerator() = default;

    //==============================================================================
    virtual void createMessagesForTime (MidiMessageArray& destBuffer,
                                        double time,
                                        ActiveNoteList&,
                                        juce::Range<int> channelNumbers,
                                        LiveClipLevel&,
                                        bool useMPEChannelMode, MPESourceID,
                                        juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer)
    {
        juce::ignoreUnused (destBuffer, time, channelNumbers, useMPEChannelMode, controllerMessagesScratchBuffer);
    }

    virtual ActiveNoteList getNotesOnAtTime (double /*time*/, juce::Range<int> /*channelNumbers*/, LiveClipLevel&)
    {
        jassertfalse; // You shouldn't be calling the default implementation of this!
        return {};
    }

    //==============================================================================
    virtual void cacheSequence (double /*offset*/, std::optional<juce::Range<double>> /*clipRange*/) {}

    virtual void setTime (double) = 0;
    virtual bool advance() = 0;

    virtual bool exhausted() = 0;
    virtual juce::MidiMessage getEvent() = 0;
};


//==============================================================================
struct EventGenerator   : public MidiGenerator
{
    EventGenerator (const choc::midi::Sequence& seq,
                    const std::vector<std::pair<size_t, size_t>>& noteOffs)
        : sequence (seq), noteOffMap (noteOffs)
    {
    }

    void createMessagesForTime (MidiMessageArray& destBuffer,
                                SequenceBeatPosition time,
                                ActiveNoteList& activeNoteList,
                                juce::Range<int> channelNumbers,
                                LiveClipLevel& clipLevel,
                                bool useMPEChannelMode, MPESourceID midiSourceID,
                                juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer) override
    {
        thread_local MidiMessageArray scratchBuffer, cleanedBufferToMerge;
        scratchBuffer.clear();
        cleanedBufferToMerge.clear();

        MidiHelpers::createMessagesForTime (scratchBuffer,
                                            sequence, noteOffMap,
                                            time,
                                            channelNumbers,
                                            clipLevel,
                                            useMPEChannelMode, midiSourceID,
                                            controllerMessagesScratchBuffer);

        // This isn't quite right as there could be notes that are turned on in the original buffer after the scratch buffer?
        for (const auto& e : scratchBuffer)
        {
            if (e.isNoteOn())
            {
                if (! activeNoteList.isNoteActive (e.getChannel(), e.getNoteNumber()))
                {
                    cleanedBufferToMerge.add (e);
                    activeNoteList.startNote (e.getChannel(), e.getNoteNumber());
                }
            }
            else if (e.isNoteOff())
            {
                if (activeNoteList.isNoteActive (e.getChannel(), e.getNoteNumber()))
                {
                    activeNoteList.clearNote (e.getChannel(), e.getNoteNumber());
                    cleanedBufferToMerge.add (e);
                }
            }
            else
            {
                cleanedBufferToMerge.add (e);
            }
        }

        destBuffer.mergeFrom (cleanedBufferToMerge);
    }

    ActiveNoteList getNotesOnAtTime (SequenceBeatPosition time, juce::Range<int> channelNumbers, LiveClipLevel& clipLevel) override
    {
        return MidiHelpers::getNotesOnAtTime (sequence, noteOffMap,
                                              time,
                                              channelNumbers,
                                              clipLevel);
    }

    void setTime (SequenceBeatPosition pos) override
    {
        auto numEvents = sequence.events.size();

        // Set the index to the start of the range
        if (numEvents != 0)
        {
            currentIndex = std::clamp<size_t> (currentIndex, 0, numEvents - 1);

            if (sequence.events[currentIndex].timeStamp >= pos)
            {
                while (currentIndex > 0 && sequence.events[currentIndex - 1].timeStamp >= pos)
                    --currentIndex;
            }
            else
            {
                while (currentIndex < numEvents && sequence.events[currentIndex].timeStamp < pos)
                    ++currentIndex;
            }
        }
    }

    juce::MidiMessage getEvent() override
    {
        [[ maybe_unused ]] auto numEvents = sequence.events.size();
        jassert (currentIndex < numEvents);

        return toMidiMessage (sequence.events[currentIndex]);
    }

    bool advance() override
    {
        ++currentIndex;
        return ! exhausted();
    }

    bool exhausted() override
    {
        return currentIndex >= sequence.events.size();
    }

    const choc::midi::Sequence& sequence;
    const std::vector<std::pair<size_t, size_t>>& noteOffMap;
    size_t currentIndex = 0;
};


//==============================================================================
//==============================================================================
class CachingMidiEventGenerator : public MidiGenerator
{
public:
    CachingMidiEventGenerator (std::vector<juce::MidiMessageSequence> seq,
                               QuantisationType qt,
                               const GrooveTemplate& grooveTemplate, float grooveStrength_)
        : sequences (std::move (seq)),
          quantisation (std::move (qt)),
          groove (grooveTemplate),
          grooveStrength (grooveStrength_)
    {
        // Cache the sequence at 0.0 time to reserve the required storage
        cacheSequence (0.0, {});

        // Reserve the scratch space for the note on/off map
        size_t maxNumEvents = 0, maxNumNoteOns = 0;

        for (auto& sequence : sequences)
        {
            size_t squenceNumEvents = 0, squenceNumNoteOns = 0;

            for (auto meh : sequence)
            {
                ++squenceNumEvents;

                if (meh->message.isNoteOn())
                    ++squenceNumNoteOns;
            }

            maxNumEvents = std::max (squenceNumEvents, maxNumEvents);
            maxNumNoteOns = std::max (squenceNumNoteOns, maxNumNoteOns);
        }

        noteOffMap.reserve (maxNumNoteOns);
        currentSequence.events.reserve (maxNumEvents);
    }

    void createMessagesForTime (MidiMessageArray& destBuffer,
                                EditBeatPosition editBeatPosition,
                                ActiveNoteList& noteList,
                                juce::Range<int> channelNumbers,
                                LiveClipLevel& clipLevel,
                                bool useMPEChannelMode, MPESourceID midiSourceID,
                                juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer) override
    {
        generator.createMessagesForTime (destBuffer,
                                         editBeatPosition + cachedSequenceOffset,
                                         noteList,
                                         channelNumbers,
                                         clipLevel,
                                         useMPEChannelMode, midiSourceID,
                                         controllerMessagesScratchBuffer);
    }

    ActiveNoteList getNotesOnAtTime (EditBeatPosition time, juce::Range<int> channelNumbers, LiveClipLevel& clipLevel) override
    {
        return MidiHelpers::getNotesOnAtTime (currentSequence, noteOffMap,
                                              time + cachedSequenceOffset,
                                              channelNumbers,
                                              clipLevel);
    }

    // The cached sequence's times have the offset added, which getEvent() removes,
    // so it's added to the times passed in to look them up in the cached sequence
    void setTime (EditBeatPosition editBeatPosition) override
    {
        generator.setTime (editBeatPosition + cachedSequenceOffset);
    }

    void cacheSequence (double offsetBeats, std::optional<juce::Range<double>> clipRange) override
    {
        // Create a new sequence by:
        // - Iterating the current sequence
        // - Adding the offset timestamp to get Edit times
        // - Applying the quantisation
        // - Applying the groove
        // - Sorting so events are in order
        // - Setting the sequence to be iterated
        // - Updating the offset used

        if (sequences.size() > 0)
            if (++currentSequenceIndex >= sequences.size())
                currentSequenceIndex = 0;

        // Create the cached sequence (without allocating)
        currentSequence.events.clear();

        if (currentSequenceIndex < sequences.size())
            MidiHelpers::addSequence (currentSequence, sequences[currentSequenceIndex], offsetBeats);

        jassert (std::is_sorted (currentSequence.begin(), currentSequence.end()));
        MidiHelpers::createNoteOffMap (noteOffMap, currentSequence);
        MidiHelpers::applyQuantisationToSequence (quantisation, false, currentSequence, noteOffMap);

        if (! groove.isEmpty())
            MidiHelpers::applyGrooveToSequence (groove, grooveStrength, currentSequence);

        currentSequence.sortEvents();

        if (clipRange)
        {
            MidiHelpers::createNoteOffMap (noteOffMap, currentSequence);
            MidiHelpers::clipSequenceToRange (currentSequence, *clipRange, noteOffMap);
        }

        MidiHelpers::createNoteOffMap (noteOffMap, currentSequence);

        cachedSequenceOffset = offsetBeats;
    }

    juce::MidiMessage getEvent() override
    {
        auto e = generator.getEvent();
        e.addToTimeStamp (-cachedSequenceOffset);
        return e;
    }

    bool advance() override
    {
        return generator.advance();
    }

    bool exhausted() override
    {
        return generator.exhausted();
    }

private:
    std::vector<juce::MidiMessageSequence> sequences;

    choc::midi::Sequence currentSequence;
    std::vector<std::pair<size_t, size_t>> noteOffMap;
    EventGenerator generator { currentSequence, noteOffMap };

    const QuantisationType quantisation;
    const GrooveTemplate groove;
    float grooveStrength = 0.0;

    size_t currentSequenceIndex = 0;
    double cachedSequenceOffset = 0.0;
};

//==============================================================================
//==============================================================================
class LoopedMidiEventGenerator : public MidiGenerator
{
public:
    LoopedMidiEventGenerator (std::unique_ptr<MidiGenerator> gen,
                              std::shared_ptr<ActiveNoteList> anl,
                              EditBeatRange clipRangeToUse,
                              ClipBeatRange loopTimesToUse)
        : generator (std::move (gen)),
          activeNoteList (std::move (anl)),
          clipRange (clipRangeToUse),
          loopTimes (loopTimesToUse)
    {
        assert (activeNoteList);
    }

    void createMessagesForTime (MidiMessageArray& destBuffer,
                                EditBeatPosition editBeatPosition,
                                ActiveNoteList& noteList,
                                juce::Range<int> channelNumbers,
                                LiveClipLevel& clipLevel,
                                bool useMPEChannelMode, MPESourceID midiSourceID,
                                juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer) override
    {
        // Ensure the correct sequence is cached
        setTime (editBeatPosition);

        generator->createMessagesForTime (destBuffer,
                                          editBeatPositionToSequenceBeatPosition (editBeatPosition),
                                          noteList,
                                          channelNumbers,
                                          clipLevel,
                                          useMPEChannelMode, midiSourceID,
                                          controllerMessagesScratchBuffer);
    }

    ActiveNoteList getNotesOnAtTime (EditBeatPosition editBeatPosition, juce::Range<int> channelNumbers, LiveClipLevel& clipLevel) override
    {
        return generator->getNotesOnAtTime (editBeatPositionToSequenceBeatPosition (editBeatPosition),
                                            channelNumbers,
                                            clipLevel);
    }

    void setTime (EditBeatPosition editBeatPosition) override
    {
        const ClipBeatPosition clipPos = editBeatPosition - clipRange.getStart();

        if (loopTimes.isEmpty())
        {
            generator->setTime (clipPos);
        }
        else
        {
            const SequenceBeatPosition sequencePos = loopTimes.getStart() + std::fmod (clipPos, loopTimes.getLength());

            setLoopIndex (static_cast<int> (clipPos / loopTimes.getLength()));
            generator->setTime (sequencePos);

            // Past the loop's last event, so carry on from the next loop, as advance() does.
            // Otherwise this is exhausted and nothing advances it to the next loop
            if (generator->exhausted())
            {
                setLoopIndex (loopIndex + 1);
                generator->setTime (0.0);
            }
        }
    }

    juce::MidiMessage getEvent() override
    {
        const auto offsetBeats = clipRange.getStart() - loopTimes.getStart() + (loopIndex * loopTimes.getLength());

        auto e = generator->getEvent();
        e.addToTimeStamp (offsetBeats);
        return e;
    }

    bool advance() override
    {
        generator->advance();

        if (exhausted() && ! loopTimes.isEmpty())
        {
            setLoopIndex (loopIndex + 1);
            generator->setTime (0.0);
        }

        return ! exhausted();
    }

    bool exhausted() override
    {
        return generator->exhausted();
    }

private:
    //==============================================================================
    std::unique_ptr<MidiGenerator> generator;
    std::shared_ptr<ActiveNoteList> activeNoteList;
    const EditBeatRange clipRange;
    const ClipBeatRange loopTimes;
    int loopIndex = 0;

    SequenceBeatPosition editBeatPositionToSequenceBeatPosition (EditBeatPosition editBeatPosition) const
    {
        const ClipBeatPosition clipPos = editBeatPosition - clipRange.getStart();

        if (loopTimes.isEmpty())
            return clipPos;

        const SequenceBeatPosition sequencePos = loopTimes.getStart() + std::fmod (clipPos, loopTimes.getLength());

        return sequencePos;
    }

    void setLoopIndex (int newLoopIndex)
    {
        if (newLoopIndex == loopIndex)
            return;

        loopIndex = newLoopIndex;
        const auto sequenceOffset = clipRange.getStart() + (loopIndex * loopTimes.getLength());
        generator->cacheSequence (sequenceOffset, loopTimes + sequenceOffset);
    }
};


//==============================================================================
class OffsetMidiEventGenerator  : public MidiGenerator
{
public:
    OffsetMidiEventGenerator (std::unique_ptr<MidiGenerator> gen,
                              ClipBeatDuration offsetToUse,
                              std::shared_ptr<BeatDuration> dynamicOffsetToUse)
        : generator (std::move (gen)),
          clipOffset (offsetToUse),
          dynamicOffset (std::move (dynamicOffsetToUse))
    {
    }

    void createMessagesForTime (MidiMessageArray& destBuffer,
                                EditBeatPosition editBeatPosition,
                                ActiveNoteList& noteList,
                                juce::Range<int> channelNumbers,
                                LiveClipLevel& clipLevel,
                                bool useMPEChannelMode, MPESourceID midiSourceID,
                                juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer) override
    {
        generator->createMessagesForTime (destBuffer,
                                          editBeatPosition + getOffset(),
                                          noteList,
                                          channelNumbers,
                                          clipLevel,
                                          useMPEChannelMode, midiSourceID,
                                          controllerMessagesScratchBuffer);
    }

    ActiveNoteList getNotesOnAtTime (EditBeatPosition editBeatPosition, juce::Range<int> channelNumbers, LiveClipLevel& clipLevel) override
    {
        return generator->getNotesOnAtTime (editBeatPosition + getOffset(),
                                            channelNumbers,
                                            clipLevel);
    }

    void setTime (EditBeatPosition editBeatPosition) override
    {
        generator->setTime (editBeatPosition + getOffset());
    }

    juce::MidiMessage getEvent() override
    {
        auto e = generator->getEvent();
        e.addToTimeStamp (-getOffset());
        return e;
    }

    bool advance() override
    {
        return generator->advance();
    }

    bool exhausted() override
    {
        return generator->exhausted();
    }

private:
    //==============================================================================
    std::unique_ptr<MidiGenerator> generator;
    const ClipBeatDuration clipOffset;
    std::shared_ptr<BeatDuration> dynamicOffset;

    ClipBeatDuration getOffset() const
    {
        return clipOffset - dynamicOffset->inBeats();
    }
};

//==============================================================================
//==============================================================================
namespace looping_midi_node
{
    /** What carries on for as long as a clip stays in the graph, through any rebuild and
        whatever is changed about the clip: the notes it has on and its dynamic offset.
    */
    struct PlaybackState
    {
        ActiveNoteList activeNotes;
        BeatDuration dynamicOffset;
    };

    inline std::shared_ptr<ActiveNoteList> getActiveNotes (const std::shared_ptr<PlaybackState>& state)
    {
        return { state, &state->activeNotes };
    }

    inline std::shared_ptr<BeatDuration> getDynamicOffset (const std::shared_ptr<PlaybackState>& state)
    {
        return { state, &state->dynamicOffset };
    }

    /** Describes what a clip plays: two clips with equal keys play the same events. */
    struct ContentKey
    {
        size_t sequencesHash = 0;   /**< Of the sequences, before any loop is applied to them. */
        BeatPosition editStart;
        BeatRange loopRange;
        BeatDuration offset;
        QuantisationType quantisation;
        GrooveTemplate groove;
        float grooveStrength = 0.0f;

        bool operator== (const ContentKey&) const = default;
    };

    /** Everything that is made from one ContentKey, for one PlaybackState.
        This is what the nodes of successive graphs share for as long as the clip's key
        stays the same. Only one of those graphs is processed at a time, and the generator
        is only used when processing, so it needs no locking.
    */
    struct Content
    {
        Content (const ContentKey& keyToUse, std::shared_ptr<PlaybackState> stateToUse,
                 std::vector<juce::MidiMessageSequence> sequences, BeatRange editRange)
            : key (keyToUse), state (std::move (stateToUse))
        {
            const EditBeatRange clipRangeRaw { editRange.getStart().inBeats(), editRange.getEnd().inBeats() };
            const ClipBeatRange loopRangeRaw { key.loopRange.getStart().inBeats(), key.loopRange.getEnd().inBeats() };

            if (! loopRangeRaw.isEmpty())
                sequences = MidiHelpers::createLoopSection (std::move (sequences), loopRangeRaw);

            auto cachingGenerator = std::make_unique<CachingMidiEventGenerator> (std::move (sequences),
                                                                                 key.quantisation, key.groove, key.grooveStrength);
            auto loopedGenerator = std::make_unique<LoopedMidiEventGenerator> (std::move (cachingGenerator),
                                                                               getActiveNotes (state), clipRangeRaw, loopRangeRaw);
            generator = std::make_unique<OffsetMidiEventGenerator> (std::move (loopedGenerator),
                                                                    key.offset.inBeats(), getDynamicOffset (state));
        }

        const ContentKey key;
        const std::shared_ptr<PlaybackState> state;
        std::unique_ptr<MidiGenerator> generator;
    };
}

//==============================================================================
/** Plays a clip's Content for one LoopingMidiNode.
    What it shares with the node it replaces is the PlaybackState, always, and the Content
    if the clip hasn't changed. Everything else here belongs to this node alone.
*/
class GeneratorAndNoteList
{
public:
    GeneratorAndNoteList (std::vector<juce::MidiMessageSequence> sequencesToUse,
                          BeatRange editRangeToUse,
                          BeatRange loopRangeToUse,
                          BeatDuration offsetToUse,
                          const QuantisationType& quantisation_,
                          const GrooveTemplate* groove_,
                          float grooveStrength_)
        : sequences (std::move (sequencesToUse)),
          key { std::hash<std::vector<juce::MidiMessageSequence>>{} (sequences),
                editRangeToUse.getStart(), loopRangeToUse, offsetToUse,
                quantisation_, groove_ != nullptr ? *groove_ : GrooveTemplate(), grooveStrength_ },
          editRange (editRangeToUse)
    {
        assert (sequences.size() > 0);
    }

    /** Initialises this with the state to play with.
        If previous is the one this is replacing, stateToUse has to be the state it uses. Its
        Content is then used if it has the same key, rather than making it again.
    */
    void initialise (std::shared_ptr<looping_midi_node::PlaybackState> stateToUse,
                     const GeneratorAndNoteList* previous)
    {
        if (isInitialised())
            return;

        assert (stateToUse != nullptr);
        assert (sequences.size() > 0);
        controllerMessagesScratchBuffer.ensureStorageAllocated (32);

        // Only the message thread sets previous's content, so it's safe to read while it's playing
        const auto previousContent = previous != nullptr ? previous->content : nullptr;
        jassert (previousContent == nullptr || previousContent->state == stateToUse);

        // Nothing has been playing the clip, so notes that are on where it starts need playing
        shouldCreateMessagesForTime = previousContent == nullptr;

        if (previousContent != nullptr
            && previousContent->state == stateToUse
            && previousContent->key == key)
        {
            content = previousContent;
        }
        else
        {
            content = std::make_shared<looping_midi_node::Content> (key, std::move (stateToUse),
                                                                    std::move (sequences), editRange);

            // What the clip plays has changed, so notes left on that it no longer plays need stopping
            shouldSendNoteOffsForNotesNoLongerPlaying = true;
        }

        sequences = {};
        activeNoteList = looping_midi_node::getActiveNotes (content->state);
        dynamicOffsetBeats = looping_midi_node::getDynamicOffset (content->state);
        generator = content->generator.get();
    }

    const std::shared_ptr<ActiveNoteList>& getActiveNoteList() const
    {
        return activeNoteList;
    }

    void processSection (MidiMessageArray& destBuffer, choc::buffer::FrameCount numSamples,
                         BeatRange sectionEditBeatRange,
                         TimeRange sectionEditTimeRange,
                         LiveClipLevel& clipLevel,
                         juce::Range<int> channelNumbers,
                         bool useMPEChannelMode,
                         MPESourceID midiSourceID,
                         bool isPlaying,
                         bool isContiguousWithPreviousBlock,
                         bool lastBlockOfLoop)
    {
        const auto secondsPerBeat = sectionEditTimeRange.getLength() / sectionEditBeatRange.getLength().inBeats();
        const auto blockStartBeatRelativeToClip = sectionEditBeatRange.getStart() - (editRange.getStart() + *dynamicOffsetBeats);

        const auto volScale = clipLevel.getGain();
        const auto isLastBlockOfClip = sectionEditBeatRange.containsInclusive ((editRange.getEnd() + *dynamicOffsetBeats));
        const double beatDurationOfOneSample = sectionEditBeatRange.getLength().inBeats() / numSamples;
        const auto timePositionOfLastSample = sectionEditTimeRange.getLength() > 0_td
                                                ? (sectionEditTimeRange.getLength() - sectionEditTimeRange.getLength() / numSamples).inSeconds()
                                                : 0.0;

        const auto clipIntersection = sectionEditBeatRange.getIntersectionWith (editRange + *dynamicOffsetBeats);
        const auto lastSection = std::exchange (lastSectionInClip, std::nullopt);
        const bool lastSectionWasInClip = lastSection && std::abs ((lastSection->end - sectionEditBeatRange.getStart()).inBeats()) < 1.0e-9;

        if (clipIntersection.isEmpty())
        {
            if (activeNoteList->areAnyNotesActive())
                MidiNodeHelpers::createNoteOffs (*activeNoteList,
                                                 destBuffer,
                                                 midiSourceID,
                                                 timePositionOfLastSample,
                                                 isPlaying);

            return;
        }

        // An event is played in the section whose samples it rounds to: one less than half a
        // sample before the end is left to the next section, which plays it at its start.
        // Section boundaries are often musical positions, e.g. a launch, a stop or a loop
        // start, so events on them come out either side by rounding errors in their beats.
        // Carrying on from the last section, events are played from where it stopped, as half a sample in
        // beats changes with the tempo and would otherwise leave events between them unplayed or played twice
        const auto halfSample = numSamples > 0 ? beatDurationOfOneSample / 2.0 : 0.0;
        const auto sectionStart = (lastSectionWasInClip && isContiguousWithPreviousBlock) ? lastSection->eventsEnd
                                                                                         : clipIntersection.getStart().inBeats() - halfSample;
        const auto sectionEnd = clipIntersection.getEnd().inBeats() - halfSample;
        lastSectionInClip = SectionEnd { sectionEditBeatRange.getEnd(), sectionEnd };

        // This turns notes off that are no longer playing due to a change in the sequence
        // It is only called when the sequence changes
        if (shouldSendNoteOffsForNotesNoLongerPlaying)
        {
            // Find the currently playing notes from the sequence
            // Send note offs for any active notes, not in that sequence
            // This should also catch note numbers being moved
            const auto currentlyPlayingNoteList = generator->getNotesOnAtTime (clipIntersection.getStart().inBeats(), channelNumbers, clipLevel);

            if (activeNoteList->areAnyNotesActive())
                activeNoteList->iterate ([&] (auto chan, auto note)
                                         {
                                             if (currentlyPlayingNoteList.isNoteActive (chan, note))
                                                 return;

                                             destBuffer.addMidiMessage (juce::MidiMessage::noteOff (chan, note), 0.0, midiSourceID);
                                             activeNoteList->clearNote (chan, note);
                                         });

            shouldSendNoteOffsForNotesNoLongerPlaying = false;
        }

        // A section starting just after the clip's start only needs to play notes on at its start if the
        // last section didn't, as it would if it ended just after the start
        if (! isContiguousWithPreviousBlock
            || (blockStartBeatRelativeToClip <= 0.00001_bd && ! lastSectionWasInClip))
        {
            MidiNodeHelpers::createNoteOffs (*activeNoteList,
                                             destBuffer,
                                             midiSourceID,
                                             0.0,
                                             isPlaying);
            shouldCreateMessagesForTime = true;
        }

        if (shouldCreateMessagesForTime)
        {
            // Notes on at the start are struck just after it, so if the clip ends before then, e.g. a loop
            // has wrapped to just before its end, they're not, as they'd be stopped before they're struck
            const auto oneSampleSeconds = numSamples > 0 ? sectionEditTimeRange.getLength().inSeconds() / numSamples : 0.0;
            const auto secondsUntilClipEnd = ((editRange.getEnd() + *dynamicOffsetBeats) - sectionEditBeatRange.getStart()).inBeats() * secondsPerBeat.inSeconds();

            if (! (isLastBlockOfClip && secondsUntilClipEnd <= 0.0001 + oneSampleSeconds))
            {
                const auto numEventsBefore = destBuffer.size();
                generator->createMessagesForTime (destBuffer, sectionStart,
                                                  *activeNoteList,
                                                  channelNumbers, clipLevel, useMPEChannelMode, midiSourceID,
                                                  controllerMessagesScratchBuffer);
                MidiNodeHelpers::clampTimeStamps (destBuffer, numEventsBefore, timePositionOfLastSample);
            }

            shouldCreateMessagesForTime = false;

            // Ensure generator is initialised
            generator->setTime (sectionStart);
        }

        // Iterate notes in blocks
        {
            for (;;)
            {
                if (generator->exhausted())
                    break;

                auto e = generator->getEvent();
                const EditBeatPosition editBeatPosition = e.getTimeStamp();

                // Ensure we stop at the clip end. Note-offs up to it are played in this section,
                // nudged back below, so they're not lost (which leads to stuck notes)
                if (editBeatPosition >= clipIntersection.getEnd().inBeats()
                    || (editBeatPosition >= sectionEnd && ! e.isNoteOff()))
                    break;

                BlockBeatPosition blockBeatPosition = editBeatPosition - sectionEditBeatRange.getStart().inBeats();

                // Skip events played by the previous section, and note-offs for notes that aren't on,
                // e.g. the end of the previous loop when this section starts on a loop's start
                if (editBeatPosition < sectionStart
                    || (e.isNoteOff() && ! activeNoteList->isNoteActive (e.getChannel(), e.getNoteNumber())))
                {
                    generator->advance();
                    continue;
                }

                blockBeatPosition = std::max (blockBeatPosition, 0.0);

                // Note-offs that are on the end boundry need to be nudged back by 1 sample so they're not lost (which leads to stuck notes)
                if (e.isNoteOff() && juce::isWithin (editBeatPosition, clipIntersection.getEnd().inBeats(), beatDurationOfOneSample))
                    blockBeatPosition = blockBeatPosition - beatDurationOfOneSample;

                e.multiplyVelocity (volScale);
                const auto eventTimeSeconds = blockBeatPosition * secondsPerBeat.inSeconds();

                // A note starting on the last sample before the loop ends would be stopped straight away,
                // and as that's done at the sample's start it would end up before the note-on and leave it on
                if (lastBlockOfLoop && e.isNoteOn() && eventTimeSeconds >= timePositionOfLastSample)
                {
                    generator->advance();
                    continue;
                }

                destBuffer.addMidiMessage (e, eventTimeSeconds, midiSourceID);

                // Update note list
                if (e.isNoteOn())
                    activeNoteList->startNote (e.getChannel(), e.getNoteNumber());
                else if (e.isNoteOff())
                    activeNoteList->clearNote (e.getChannel(), e.getNoteNumber());

                generator->advance();
            }
        }

        if (lastBlockOfLoop)
            MidiNodeHelpers::createNoteOffs (*activeNoteList,
                                             destBuffer,
                                             midiSourceID,
                                             timePositionOfLastSample,
                                             isPlaying);

        if (isLastBlockOfClip)
        {
            const auto endOfClipBeats = (editRange.getEnd() + *dynamicOffsetBeats) - sectionEditBeatRange.getStart();

            // If the section ends right at the end of the clip, we need to nudge the note-offs back so they get played in this buffer
            auto eventTimeSeconds = (endOfClipBeats.inBeats() - beatDurationOfOneSample) * secondsPerBeat.inSeconds();

            MidiNodeHelpers::createNoteOffs (*activeNoteList,
                                             destBuffer,
                                             midiSourceID,
                                             eventTimeSeconds,
                                             isPlaying);
        }
    }

    bool isInitialised() const
    {
        return content != nullptr;
    }

    /** Returns the generator in use, which is shared with the one this replaced if the clip hadn't changed. */
    const MidiGenerator* getGenerator() const
    {
        return generator;
    }

private:
    std::vector<juce::MidiMessageSequence> sequences;   // Only held until initialise is called
    const looping_midi_node::ContentKey key;
    const BeatRange editRange;

    // Set by initialise. The rest refer to what the content holds
    std::shared_ptr<looping_midi_node::Content> content;
    std::shared_ptr<ActiveNoteList> activeNoteList;
    std::shared_ptr<BeatDuration> dynamicOffsetBeats;
    MidiGenerator* generator = nullptr;

    bool shouldCreateMessagesForTime = false, shouldSendNoteOffsForNotesNoLongerPlaying = false;

    // Where the last section in the clip ended and where it stopped playing events, so they carry on from there
    struct SectionEnd
    {
        BeatPosition end;
        double eventsEnd = 0.0;
    };

    std::optional<SectionEnd> lastSectionInClip;

    juce::Array<juce::MidiMessage> controllerMessagesScratchBuffer;
};


//==============================================================================
//==============================================================================
LoopingMidiNode::LoopingMidiNode (std::vector<juce::MidiMessageSequence> sequences,
                                  juce::Range<int> midiChannelNumbers,
                                  bool useMPE,
                                  BeatRange editTimeRange,
                                  BeatRange sequenceLoopRange,
                                  BeatDuration sequenceOffset,
                                  LiveClipLevel liveClipLevel,
                                  ProcessState& processStateToUse,
                                  EditItemID editItemIDToUse,
                                  const QuantisationType& quantisation,
                                  const GrooveTemplate* groove,
                                  float grooveStrength,
                                  std::function<bool()> shouldBeMuted)
    : TracktionEngineNode (processStateToUse),
      channelNumbers (midiChannelNumbers),
      useMPEChannelMode (useMPE),
      editRange (editTimeRange),
      clipLevel (liveClipLevel),
      editItemID (editItemIDToUse),
      shouldBeMutedDelegate (std::move (shouldBeMuted)),
      wasMute (liveClipLevel.isMute())
{
    setOptimisations ({ .prefetch = tracktion::graph::PrefetchBlock::no });

    jassert (! sequences.empty());
    // -1 from the channel numbers end here as Range end is exclusive
    jassert (channelNumbers.getStart() > 0 && (channelNumbers.getEnd() - 1) <= 16);

    playbackState = std::make_shared<looping_midi_node::PlaybackState>();

    // Create this now but don't initialise it until we know if there's an
    // old node whose state it has to carry on with, this happens in prepareToPlay
    generatorAndNoteList = std::make_unique<GeneratorAndNoteList> (std::move (sequences),
                                                                   editTimeRange,
                                                                   sequenceLoopRange,
                                                                   sequenceOffset,
                                                                   quantisation,
                                                                   groove,
                                                                   grooveStrength);
}

const std::shared_ptr<ActiveNoteList>& LoopingMidiNode::getActiveNoteList() const
{
    return generatorAndNoteList->getActiveNoteList();
}

//==============================================================================
void LoopingMidiNode::setDynamicOffsetBeats (BeatDuration newOffset)
{
    if (juce::approximatelyEqual (playbackState->dynamicOffset.inBeats(), newOffset.inBeats()))
        return;

    playbackState->dynamicOffset = newOffset;
}

void LoopingMidiNode::killActiveNotes (MidiMessageArray& dest, double timestampForNoteOffs)
{
    MidiNodeHelpers::createNoteOffs (*generatorAndNoteList->getActiveNoteList(),
                                     dest,
                                     midiSourceID,
                                     timestampForNoteOffs,
                                     getPlayHead().isPlaying());
}

//==============================================================================
tracktion::graph::NodeProperties LoopingMidiNode::getNodeProperties()
{
    tracktion::graph::NodeProperties props;
    props.hasMidi = true;
    props.nodeID = (size_t) editItemID.getRawID();
    return props;
}

void LoopingMidiNode::prepareToPlay (const tracktion::graph::PlaybackInitialisationInfo& info)
{
    if (generatorAndNoteList->isInitialised())
    {
        // We shouldn't be getting initialised twice if the graph to replace is only preset on subsequent times
        jassert (info.nodeGraphToReplace == nullptr);
        return;
    }

    const GeneratorAndNoteList* oldGeneratorAndNoteList = nullptr;

    // Carry on with the state of the node this replaces, and with what it plays if that's the same
    if (auto oldNode = findNodeWithIDIfNonZero<LoopingMidiNode> (info.nodeGraphToReplace, getNodeProperties().nodeID))
    {
        midiSourceID = oldNode->midiSourceID;
        playbackState = oldNode->playbackState;
        oldGeneratorAndNoteList = oldNode->generatorAndNoteList.get();
    }

    generatorAndNoteList->initialise (playbackState, oldGeneratorAndNoteList);
}

bool LoopingMidiNode::isReadyToProcess()
{
    return true;
}

void LoopingMidiNode::process (ProcessContext& pc)
{
    SCOPED_REALTIME_CHECK
    if (shouldBeMutedDelegate && shouldBeMutedDelegate())
        return;

    const auto isPlaying = getPlayHead().isPlaying();

    if (const bool mute = clipLevel.isMute(); mute)
    {
        if (mute != wasMute)
        {
            wasMute = mute;
            MidiNodeHelpers::createNoteOffs (*generatorAndNoteList->getActiveNoteList(),
                                             pc.buffers.midi,
                                             midiSourceID,
                                             (getEditTimeRange().getLength() - 10us).inSeconds(),
                                             isPlaying);
        }

        return;
    }

    generatorAndNoteList->processSection (pc.buffers.midi, pc.numSamples,
                                          getEditBeatRange(),
                                          getEditTimeRange(),
                                          clipLevel,
                                          channelNumbers,
                                          useMPEChannelMode,
                                          midiSourceID,
                                          isPlaying,
                                          getPlayHeadState().isContiguousWithPreviousBlock(),
                                          getPlayHeadState().isLastBlockOfLoop());
}

} // namespace tracktion::inline engine
