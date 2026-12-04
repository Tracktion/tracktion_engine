/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

/** */
class MidiInputDevice : public InputDevice,
                        public juce::MidiInputCallback,
                        private juce::Timer,
                        private juce::MidiKeyboardStateListener
{
public:
    MidiInputDevice (Engine&, juce::String name, juce::String deviceID);
    ~MidiInputDevice() override;

    virtual juce::String openDevice() = 0;
    virtual void closeDevice() = 0;

    void setEnabled (bool) override;
    bool isMidi() const override                    { return true; }

    MidiChannel getChannelToUse() const noexcept    { return channelToUse; }
    void setChannelToUse (int);

    int getProgramToUse() const noexcept            { return programToUse; }
    void setProgramToUse (int);

    void setBankToUse (int);
    int getBankToUse() const                        { return bankToUse; }

    void setChannelAllowed (int midiChannel, bool);
    bool isChannelAllowed (int midiChannel) const   { return ! disallowedChannels[midiChannel - 1]; }

    struct NoteFilterRange
    {
        int startNote = 0, endNote = 128;

        void set (int start, int end)
        {
            startNote = std::min (127, std::max (0, start));
            endNote = std::min (128, std::max (startNote + 1, end));
        }

        bool isAllNotes() const     { return startNote == 0 && endNote == 128; }
    };

    void setNoteFilterRange (NoteFilterRange);
    NoteFilterRange getNoteFilterRange() const      { return noteFilterRange; }

    void setOverridingNoteVelocities (bool);
    bool isOverridingNoteVelocities() const         { return overrideNoteVels; }

    void setManualAdjustmentMs (double);
    double getManualAdjustmentMs() const            { return manualAdjustMs; }

    void setMinimumLengthMs (double);
    double getMinimumLengthMs() const               { return minimumLengthMs; }

    /** Returns true if the given device is an MPE device and so should always record incoming MIDI to Note Expression. */
    bool isMPEDevice() const;

    //==============================================================================
    void masterTimeUpdate (double time) override;
    void connectionStateChanged();

    /// Updates the timestamp of the message and handles sending it out to
    /// listeners.  false if the given message has been filtered out by channel
    /// or  number.
    bool handleIncomingMessage (juce::MidiMessage&);

    //==============================================================================
    /** A function that can take notes played on this device before they're recorded or sent to tracks.
        It's passed a note-on and returns true to take it, or false to let it carry on as normal.
        If it takes a note-on, it's also passed the note-off that goes with it, which is always taken.

        The timestamp is in seconds, in terms of juce::Time::getMillisecondCounterHiRes().

        It's called on whichever thread the MIDI arrives on, usually the driver's, with a lock held.
        So it must be quick, and it mustn't call setNoteConsumer or send any MIDI to this device.
    */
    using NoteConsumer = std::function<bool (const juce::MidiMessage&)>;

    /** Sets the function that can take this device's notes, or clears it if this is nullptr.

        Once this returns, the previous function isn't running and won't be called again, so whatever
        it captured can be deleted. It isn't told about the notes it still held, but their note-offs
        are still taken when they arrive, so tracks never get a note-off without its note-on.

        This is for physical and virtual devices. Track devices' MIDI arrives on the audio thread so
        they never call it, and nor do the devices of a HostedAudioDeviceInterface.
        A device has one function at a time and this isn't saved.
    */
    void setNoteConsumer (NoteConsumer);

    /** Records a message and sends it to tracks as if it had been played on this device.
        It isn't offered to the NoteConsumer, so this is how to play something in place of the notes
        that took. It also skips the device's channel and note filters and velocity override, control
        surfaces, and any virtual devices that this device feeds.
        The timestamp is as for NoteConsumer, or 0 for now.
    */
    void injectMessage (juce::MidiMessage, MPESourceID);

    //==============================================================================
    void addInstance (MidiInputDeviceInstanceBase*);
    void removeInstance (MidiInputDeviceInstanceBase*);

    virtual void loadProps() = 0;

    bool mergeRecordings = true;
    bool recordingEnabled = true;
    bool replaceExistingClips = false;
    bool recordToNoteAutomation = false;
    QuantisationType quantisation;

    enum class MergeMode { always, never, optional };

    Clip* addMidiAsTransaction (Edit&, EditItemID targetID,
                                Clip* takeClip, juce::MidiMessageSequence,
                                TimeRange markedRange, MergeMode, MidiChannel);

    juce::MidiKeyboardState keyboardState;

    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    virtual void handleIncomingMidiMessage (const juce::MidiMessage&, MPESourceID) = 0;

    RetrospectiveMidiBuffer* getRetrospectiveMidiBuffer() const     { return retrospectiveBuffer.get(); }
    void updateRetrospectiveBufferLength (double length) override;
    double getAdjustSecs() const                                    { return adjustSecs; }

    juce::Array<AudioTrack*> getDestinationTracks();

    MidiChannel getMidiChannelFor (int rawChannelNumber) const;
    MPESourceID getMPESourceID() const                              { return midiSourceID; }

    //==============================================================================
    /** Gets notified (lazily, not in real-time) when any MidiInputDevice's key's state changes. */
    struct MidiKeyChangeDispatcher
    {
        struct Listener
        {
            virtual ~Listener() {}

            /** Callback to indicate notes have been played for the given track. */
            virtual void midiKeyStateChanged (AudioTrack*, const juce::Array<int>& notesOn, const juce::Array<int>& vels, const juce::Array<int>& notesOff) = 0;
        };

        juce::ListenerList<Listener> listeners;

    private:
        friend class juce::SharedResourcePointer<MidiKeyChangeDispatcher>;
        MidiKeyChangeDispatcher() {}
    };

protected:
    class MidiEventSnifferNode;
    class NoteDispatcher;

    std::atomic<double> adjustSecs { 0 };
    double manualAdjustMs = 0;
    double minimumLengthMs = 0;
    bool overrideNoteVels = false, eventReceivedFromDevice = false;
    juce::BigInteger disallowedChannels;
    MidiChannel channelToUse;
    int programToUse = 0;
    int bankToUse = 0;
    NoteFilterRange noteFilterRange;

    MPESourceID midiSourceID = createUniqueMPESourceID();

    std::unique_ptr<NoteDispatcher> noteDispatcher;
    std::vector<double> lastNoteOns;

    juce::CriticalSection noteLock;
    bool keysDown[128], keysUp[128];
    uint8_t keyDownVelocities[128];
    juce::SharedResourcePointer<MidiKeyChangeDispatcher> midiKeyChangeDispatcher;

    juce::CriticalSection instanceLock;
    juce::Array<MidiInputDeviceInstanceBase*> instances;
    std::unique_ptr<RetrospectiveMidiBuffer> retrospectiveBuffer;

    std::mutex noteConsumerMutex;
    NoteConsumer noteConsumer;
    ActiveNoteList consumedNotes;           // Every note whose note-off has still to be taken
    ActiveNoteList currentConsumerNotes;    // The ones the current noteConsumer took, so is told about

    bool consumeNote (const juce::MidiMessage&);
    void recordAndNotify (juce::MidiMessage&);

    void handleNoteOn (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNoteNumber, float velocity) override;

    void timerCallback() override;

    void sendNoteOnToMidiKeyListeners (juce::MidiMessage&);

    void loadMidiProps (const juce::XmlElement*);
    void saveMidiProps (juce::XmlElement&);

    void sendMessageToInstances (const juce::MidiMessage&, MPESourceID);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiInputDevice)
};

} // namespace tracktion::inline engine
