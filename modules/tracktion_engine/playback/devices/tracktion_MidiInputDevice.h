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
    /** A function that can take notes arriving at one Edit's instance of a MIDI input, before
        they're recorded or sent to its tracks.
        It's passed a note-on and returns true to take it, or false to let it carry on as normal.
        If it takes a note-on, it's also passed the note-off that goes with it, which is always taken.

        The timestamp is in seconds, in terms of juce::Time::getMillisecondCounterHiRes().

        It's called on whichever thread the MIDI arrives on, usually the driver's, with a lock held.
        So it must be quick, and it mustn't call setNoteConsumer or send any MIDI to the device.
    */
    using NoteConsumer = std::function<bool (const juce::MidiMessage&)>;

    /** Sets the function that can take notes arriving at an instance of a MIDI input, or clears it
        if this is nullptr. Only that instance's Edit is affected: others using the same device still
        get the notes, and so do the device's retrospective buffer and key listeners.

        Once this returns, the previous function isn't running and won't be called again, so whatever
        it captured can be deleted. It isn't told about the notes it still held, but their note-offs
        are still taken when they arrive, so tracks never get a note-off without its note-on.

        This is for instances of physical and virtual MIDI devices, as track devices and the devices
        of a HostedAudioDeviceInterface get their MIDI on the audio thread. The instance must be one
        of a MIDI input.

        An instance has one function at a time and it goes with the instance, so re-set it when the
        instances are re-created.
        @see TransportControl::Listener::playbackContextChanged
    */
    static void setNoteConsumer (InputDeviceInstance&, NoteConsumer);

    /** Records a MIDI message and sends it to an instance's tracks as if it had arrived from the
        device, but only for that instance. It isn't offered to the NoteConsumer, so this is how to
        play something in place of the notes that took.
        The timestamp is as for NoteConsumer, or 0 for now. The instance must be one of a MIDI input.
    */
    static void injectMidiMessage (InputDeviceInstance&, juce::MidiMessage, MPESourceID);

    //==============================================================================
    void addInstance (MidiInputDeviceInstanceBase*);
    void removeInstance (MidiInputDeviceInstanceBase*);

    /** @internal */
    void sendMessageToInstance (MidiInputDeviceInstanceBase&, const juce::MidiMessage&, MPESourceID);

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

    juce::CriticalSection instanceLock;     // Held whilst sending to an instance, so only one thread does at a time
    juce::Array<MidiInputDeviceInstanceBase*> instances;
    std::unique_ptr<RetrospectiveMidiBuffer> retrospectiveBuffer;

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
