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
    static juce::String describe (const juce::MidiMessage& m)
    {
        return (m.isNoteOn() ? "+" : m.isNoteOff() ? "-" : "c") + juce::String (m.isNoteOnOrOff() ? m.getNoteNumber() : m.getControllerNumber()) + " ";
    }

    /** An Edit using a device, keeping what gets past the NoteConsumer, as "+60" and "-60". */
    struct TestEdit  : private InputDeviceInstance::Consumer
    {
        TestEdit (Engine& e, MidiInputDevice& d)
            : edit (test_utilities::createTestEdit (e, 1, Edit::EditRole::forEditing)), device (d)
        {
            allocate();
        }

        ~TestEdit() override
        {
            free();
        }

        void allocate()
        {
            edit->getTransport().ensureContextAllocated();
            auto context = edit->getCurrentPlaybackContext();
            REQUIRE (context != nullptr);

            context->addMidiInputDeviceInstance (device);
            instance = context->getInputFor (&device);
            REQUIRE (instance != nullptr);
            instance->addConsumer (this);
        }

        void free()
        {
            if (instance != nullptr)
                instance->removeConsumer (this);

            instance = nullptr;
            edit->getTransport().freePlaybackContext();
        }

        void handleIncomingMidiMessage (const juce::MidiMessage& m, MPESourceID) override
        {
            passed << describe (m);
            lastTime = m.getTimeStamp();
        }

        std::unique_ptr<Edit> edit;
        MidiInputDevice& device;
        InputDeviceInstance* instance = nullptr;
        juce::String passed;
        double lastTime = 0;
    };
}

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("MidiInputDevice: NoteConsumer")
    {
        using namespace midi_input_device_tests;
        auto& engine = *Engine::getEngines()[0];
        VirtualMidiInputDevice device (engine, "Test", InputDevice::virtualMidiDevice, "test_note_consumer", false);
        TestEdit edit (engine, device);
        auto& instance = *edit.instance;
        juce::String taken;

        auto on  = [&] (int note, int channel = 1)  { device.handleIncomingMidiMessage (juce::MidiMessage::noteOn (channel, note, (juce::uint8) 100), {}); };
        auto off = [&] (int note, int channel = 1)  { device.handleIncomingMidiMessage (juce::MidiMessage::noteOff (channel, note), {}); };

        auto takeBelow60 = [&taken] (const juce::MidiMessage& m)
        {
            taken << describe (m);
            return m.getNoteNumber() < 60;
        };

        SUBCASE ("Taken notes go no further and the others do")
        {
            MidiInputDevice::setNoteConsumer (instance, takeBelow60);
            on (40);
            on (70);
            off (40);
            off (70);
            device.handleIncomingMidiMessage (juce::MidiMessage::controllerEvent (1, 64, 127), {});

            CHECK_EQ (taken, juce::String ("+40 +70 -40 "));
            CHECK_EQ (edit.passed, juce::String ("+70 -70 c64 "));
        }

        SUBCASE ("Another Edit using the device gets the notes one takes, and not the ones it injects")
        {
            TestEdit other (engine, device);
            MidiInputDevice::setNoteConsumer (instance, takeBelow60);

            on (40);
            off (40);
            MidiInputDevice::injectMidiMessage (instance, juce::MidiMessage::noteOn (1, 52, (juce::uint8) 100), {});
            MidiInputDevice::injectMidiMessage (instance, juce::MidiMessage::noteOff (1, 52), {});

            CHECK_EQ (taken, juce::String ("+40 -40 "));
            CHECK_EQ (edit.passed, juce::String ("+52 -52 "));
            CHECK_EQ (other.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("It goes with the instance")
        {
            auto captured = std::make_shared<int> (0);
            MidiInputDevice::setNoteConsumer (instance, [captured] (auto&) { return true; });
            on (40);
            edit.free();
            CHECK_EQ (captured.use_count(), 1);

            edit.allocate();
            on (41);
            CHECK_EQ (edit.passed, juce::String ("+41 "));
        }

        SUBCASE ("Clearing it while a note is held still takes the note-off, without calling it")
        {
            MidiInputDevice::setNoteConsumer (instance, takeBelow60);
            on (40);
            MidiInputDevice::setNoteConsumer (instance, nullptr);
            off (40);
            CHECK_EQ (taken, juce::String ("+40 "));
            CHECK_EQ (edit.passed, juce::String());

            on (40);
            off (40);
            CHECK_EQ (edit.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("A new function isn't told about the notes the last one took")
        {
            MidiInputDevice::setNoteConsumer (instance, takeBelow60);
            on (40);

            juce::String takenByNew;
            MidiInputDevice::setNoteConsumer (instance, [&takenByNew] (auto& m) { takenByNew << describe (m); return true; });
            off (40);
            CHECK_EQ (takenByNew, juce::String());

            on (41);
            off (41);
            CHECK_EQ (takenByNew, juce::String ("+41 -41 "));
            CHECK_EQ (edit.passed, juce::String());
        }

        SUBCASE ("A note held from before it was set gets its note-off")
        {
            on (40);
            MidiInputDevice::setNoteConsumer (instance, takeBelow60);
            off (40);
            CHECK_EQ (taken, juce::String());
            CHECK_EQ (edit.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("Channels are separate")
        {
            MidiInputDevice::setNoteConsumer (instance, [] (auto& m) { return m.getChannel() == 2; });
            on (40, 1);
            on (40, 2);
            off (40, 2);
            off (40, 1);
            CHECK_EQ (edit.passed, juce::String ("+40 -40 "));
        }

        SUBCASE ("Timestamps are on the system clock, and an injected one lines up with the key it's for")
        {
            double keyTime = 0;
            MidiInputDevice::setNoteConsumer (instance, [&keyTime] (auto& m) { keyTime = m.getTimeStamp(); return true; });
            const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;
            on (40);
            CHECK (keyTime == doctest::Approx (now).epsilon (0.001));

            MidiInputDevice::injectMidiMessage (instance, juce::MidiMessage::noteOn (1, 52, (juce::uint8) 100).withTimeStamp (keyTime), {});
            CHECK (edit.lastTime - device.getAdjustSecs() == doctest::Approx (keyTime).epsilon (0.001));
        }

        SUBCASE ("Once it's cleared, what it captured is released and it isn't running")
        {
            auto captured = std::make_shared<std::atomic<int>> (0);
            std::atomic<bool> shouldStop { false };

            std::thread midiThread ([&]
            {
                while (! shouldStop)
                {
                    on (40);
                    off (40);
                }
            });

            for (int i = 0; i < 1000; ++i)
            {
                MidiInputDevice::setNoteConsumer (instance, [captured] (auto&) { ++*captured; return true; });
                MidiInputDevice::setNoteConsumer (instance, nullptr);
                CHECK_EQ (captured.use_count(), 1);
            }

            shouldStop = true;
            midiThread.join();
        }
    }
}

} // namespace tracktion::inline engine

#endif
