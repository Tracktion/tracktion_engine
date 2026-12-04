/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_MIDI_INPUT_DEVICE

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine
{

namespace midi_input_device_tests
{
    /** Keeps what gets past the NoteConsumer, as "+60" and "-60". */
    struct TestMidiInputDevice  : public MidiInputDevice
    {
        TestMidiInputDevice (Engine& e) : MidiInputDevice (e, "Test", "test") {}

        using MidiInputDevice::handleIncomingMidiMessage;

        void handleIncomingMidiMessage (const juce::MidiMessage& m, MPESourceID) override
        {
            auto message = m;

            if (handleIncomingMessage (message))
                passed << describe (message);
        }

        static juce::String describe (const juce::MidiMessage& m)
        {
            return (m.isNoteOn() ? "+" : m.isNoteOff() ? "-" : "c") + juce::String (m.isNoteOnOrOff() ? m.getNoteNumber() : m.getControllerNumber()) + " ";
        }

        void on (int note, int channel = 1)     { handleIncomingMidiMessage (juce::MidiMessage::noteOn (channel, note, (juce::uint8) 100), {}); }
        void off (int note, int channel = 1)    { handleIncomingMidiMessage (juce::MidiMessage::noteOff (channel, note), {}); }

        InputDeviceInstance* createInstance (EditPlaybackContext&) override     { return {}; }
        DeviceType getDeviceType() const override                               { return virtualMidiDevice; }
        juce::String getDeviceTypeDescription() const override                  { return {}; }
        juce::String openDevice() override                                      { return {}; }
        void closeDevice() override                                             {}
        void loadProps() override                                               {}
        void saveProps() override                                               {}

        juce::String passed;
    };
}

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("MidiInputDevice: NoteConsumer")
    {
        using namespace midi_input_device_tests;
        TestMidiInputDevice device (*Engine::getEngines()[0]);
        juce::String taken;

        auto takeBelow60 = [&taken] (const juce::MidiMessage& m)
        {
            taken << TestMidiInputDevice::describe (m);
            return m.getNoteNumber() < 60;
        };

        SUBCASE ("Taken notes go no further and the others do")
        {
            device.setNoteConsumer (takeBelow60);
            device.on (40);
            device.on (70);
            device.off (40);
            device.off (70);
            device.handleIncomingMidiMessage (juce::MidiMessage::controllerEvent (1, 64, 127), {});

            CHECK_EQ (taken, juce::String ("+40 +70 -40 "));
            CHECK_EQ (device.passed, juce::String ("+70 -70 c64 "));
        }

        SUBCASE ("Clearing it while a note is held still takes the note-off, without calling it")
        {
            device.setNoteConsumer (takeBelow60);
            device.on (40);
            device.setNoteConsumer (nullptr);
            device.off (40);
            CHECK_EQ (taken, juce::String ("+40 "));
            CHECK_EQ (device.passed, juce::String());

            device.on (40);
            device.off (40);
            CHECK_EQ (device.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("A new function isn't told about the notes the last one took")
        {
            device.setNoteConsumer (takeBelow60);
            device.on (40);

            juce::String takenByNew;
            device.setNoteConsumer ([&takenByNew] (auto& m) { takenByNew << TestMidiInputDevice::describe (m); return true; });
            device.off (40);
            CHECK_EQ (takenByNew, juce::String());

            device.on (41);
            device.off (41);
            CHECK_EQ (takenByNew, juce::String ("+41 -41 "));
            CHECK_EQ (device.passed, juce::String());
        }

        SUBCASE ("A note held from before it was set gets its note-off")
        {
            device.on (40);
            device.setNoteConsumer (takeBelow60);
            device.off (40);
            CHECK_EQ (taken, juce::String());
            CHECK_EQ (device.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("Channels are separate")
        {
            device.setNoteConsumer ([] (auto& m) { return m.getChannel() == 2; });
            device.on (40, 1);
            device.on (40, 2);
            device.off (40, 2);
            device.off (40, 1);
            CHECK_EQ (device.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("Injected messages aren't offered to it")
        {
            device.setNoteConsumer (takeBelow60);
            device.injectMessage (juce::MidiMessage::noteOn (1, 40, (juce::uint8) 100), {});
            device.injectMessage (juce::MidiMessage::noteOff (1, 40), {});
            CHECK_EQ (taken, juce::String());
        }

        SUBCASE ("Once it's cleared, what it captured is released and it isn't running")
        {
            auto captured = std::make_shared<std::atomic<int>> (0);
            std::atomic<bool> shouldStop { false };

            std::thread midiThread ([&]
            {
                while (! shouldStop)
                {
                    device.on (40);
                    device.off (40);
                }
            });

            for (int i = 0; i < 1000; ++i)
            {
                device.setNoteConsumer ([captured] (auto&) { ++*captured; return true; });
                device.setNoteConsumer (nullptr);
                CHECK_EQ (captured.use_count(), 1);
            }

            shouldStop = true;
            midiThread.join();
        }
    }
}

} // namespace tracktion::inline engine

#endif
