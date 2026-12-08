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

namespace MidiNodeHelpers
{
    /** Moves any messages from an index on that are timestamped after a time back to it.
        Notes struck just after a jump (see createMessagesForTime) are dropped if they're after the
        end of the section, which can be shorter than their offset, e.g. just after a loop's wrapped.
    */
    inline void clampTimeStamps (MidiMessageArray& midi, int startIndex, double maxTimeStamp)
    {
        for (int i = startIndex; i < midi.size(); ++i)
            if (midi[i].getTimeStamp() > maxTimeStamp)
                midi[i].setTimeStamp (maxTimeStamp);
    }

    inline void createMessagesForTime (MidiMessageArray& destBuffer,
                                       const juce::MidiMessageSequence& sourceSequence,
                                       double time,
                                       juce::Range<int> channelNumbers,
                                       LiveClipLevel& clipLevel,
                                       bool useMPEChannelMode,
                                       MPESourceID midiSourceID,
                                       juce::Array<juce::MidiMessage>& controllerMessagesScratchBuffer)
    {
        if (useMPEChannelMode)
        {
            const int indexOfTime = sourceSequence.getNextIndexAtTime (time);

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

                // createControllerUpdatesForTime only reads the sequence but isn't declared const in JUCE
                auto& nonConstSequence = const_cast<juce::MidiMessageSequence&> (sourceSequence);

                for (int i = channelNumbers.getStart(); i < channelNumbers.getEnd(); ++i)
                    nonConstSequence.createControllerUpdatesForTime (i, time, controllerMessagesScratchBuffer);

                for (auto& m : controllerMessagesScratchBuffer)
                    destBuffer.addMidiMessage (m, 0.0001, midiSourceID);
            }

            if (! clipLevel.isMute())
            {
                auto volScale = clipLevel.getGain();

                for (int i = 0; i < sourceSequence.getNumEvents(); ++i)
                {
                    if (auto meh = sourceSequence.getEventPointer (i))
                    {
                        if (meh->noteOffObject != nullptr
                            && meh->message.isNoteOn())
                        {
                            if (meh->message.getTimeStamp() >= time)
                                break;

                            // don't play very short notes or ones that have already finished
                            if (meh->noteOffObject->message.getTimeStamp() > time + 0.0001)
                            {
                                juce::MidiMessage m (meh->message);
                                m.multiplyVelocity (volScale);

                                // give these a tiny offset to make sure they're played after the controller updates
                                destBuffer.addMidiMessage (m, 0.0001, midiSourceID);
                            }
                        }
                    }
                }
            }
        }
    }

    inline void createNoteOffs (MidiMessageArray& destination, const juce::MidiMessageSequence& sourceSequence,
                                MPESourceID midiSourceID,
                                double time, double midiTimeOffset, bool isPlaying)
    {
        int activeChannels = 0;

        for (int i = 0; i < sourceSequence.getNumEvents(); ++i)
        {
            if (auto meh = sourceSequence.getEventPointer (i))
            {
                if (meh->message.isNoteOn())
                {
                    activeChannels |= (1 << meh->message.getChannel());

                    if (meh->message.getTimeStamp() < time
                         && meh->noteOffObject != nullptr
                         && meh->noteOffObject->message.getTimeStamp() >= time)
                        destination.addMidiMessage (meh->noteOffObject->message, midiTimeOffset, midiSourceID);
                }
            }
            else
            {
                break;
            }
        }

        for (int i = 1; i <= 16; ++i)
        {
            if ((activeChannels & (1 << i)) != 0)
            {
                destination.addMidiMessage (juce::MidiMessage::controllerEvent (i, 66 /* sustain pedal off */, 0), midiTimeOffset, midiSourceID);
                destination.addMidiMessage (juce::MidiMessage::controllerEvent (i, 64 /* hold pedal off */, 0), midiTimeOffset, midiSourceID);

                // NB: Some buggy plugins seem to fail to respond to note-ons if they are preceded
                // by an all-notes-off, so avoid this while playing.
                if (! isPlaying)
                    destination.addMidiMessage (juce::MidiMessage::allNotesOff (i), midiTimeOffset, midiSourceID);
            }
        }
    }

    /** Asserts if any MIDI messages are timestamped outside the given range. */
    inline void sanityCheckMidiBuffer (const MidiMessageArray& midi, double maxTimeStamp)
    {
        for (const auto& m : midi)
            jassertquiet (m.getTimeStamp() < maxTimeStamp);
    }

    inline void createNoteOffs (ActiveNoteList& activeNoteList,
                                MidiMessageArray& destination,
                                MPESourceID midiSourceID,
                                double midiTimeOffset, bool isPlaying)
    {
        int activeChannels = 0;

        // First send note-off events for currently playing notes
        activeNoteList.iterate ([&] (int channel, int noteNumber)
                                {
                                    activeChannels |= (1 << channel);
                                    destination.addMidiMessage (juce::MidiMessage::noteOff (channel, noteNumber), midiTimeOffset, midiSourceID);
                                });
        activeNoteList.reset();

        // Send controller off events for used channels
        for (int i = 1; i <= 16; ++i)
        {
            if ((activeChannels & (1 << i)) != 0)
            {
                destination.addMidiMessage (juce::MidiMessage::controllerEvent (i, 66 /* sustain pedal off */, 0), midiTimeOffset, midiSourceID);
                destination.addMidiMessage (juce::MidiMessage::controllerEvent (i, 64 /* hold pedal off */, 0), midiTimeOffset, midiSourceID);

                // NB: Some buggy plugins seem to fail to respond to note-ons if they are preceded
                // by an all-notes-off, so avoid this while playing.
                if (! isPlaying)
                    destination.addMidiMessage (juce::MidiMessage::allNotesOff (i), midiTimeOffset, midiSourceID);
            }
        }
    }
}

} // namespace tracktion::inline engine
