/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#pragma once

namespace tracktion::inline engine
{

//==============================================================================
//==============================================================================
/**
    A handle used to control the launching of a clip.
    This doesn't directly map on to playback beat positions of the clip, it just
    handles the start/stop status in relation to the Edit timeline.
    Once this has been retrieved by calling update, this needs to be wrapped in
    to playback actions.
*/
class LaunchHandle
{
public:
    //==============================================================================
    enum class PlayState : char
    {
        stopped,
        playing
    };

    enum class QueueState : char
    {
        stopQueued,
        playQueued
    };

    //==============================================================================
    /** Creates a LaunchHandle. */
    LaunchHandle() = default;

    /** Creates a copy of another LaunchHandle. */
    LaunchHandle (const LaunchHandle&);

    /** Returns the current playback state. */
    PlayState getPlayingStatus() const;

    /** Returns the current queue state. */
    std::optional<QueueState> getQueuedStatus() const;

    /** Returns the current queued event time. */
    std::optional<MonotonicBeat> getQueuedEventPosition() const;

    /** Start playing, optionally at a given beat position. */
    void play (std::optional<MonotonicBeat>);

    /** Stop playing, optionally at a given beat position. */
    void stop (std::optional<MonotonicBeat>);

    /** Stops at the end of a timed play (a one-shot's length or a follow action's
        time), unless a play is queued, which then carries on instead.
        @returns true if this stop was queued and no stop already was, so a
                 follow action should run
    */
    bool stopAtEndOfPlay (MonotonicBeat);

    /** Starts playing, as if it was started at the same time as the given LaunchHandle.
        This can optionally be delayed by supplying a MonotonicBeat to start at.
    */
    void playSynced (const LaunchHandle&, std::optional<MonotonicBeat>);

    /** Sets a duration to loop.
        If enabled, this will loop the handle's play duration as if it was re-triggered every duration.
        Set the nullopt to cancel looping.
    */
    void setLooping (std::optional<BeatDuration>);

    /** Moves the playhead by a given number of beats. */
    void nudge (BeatDuration);

    //==============================================================================
    /** Represents two beat ranges where the play state can be different in each. */
    struct SplitStatus
    {
        bool playing1 = false, playing2 = false;
        BeatRange range1, range2;

        bool isSplit = false;
        std::optional<BeatPosition> playStartTime1, playStartTime2;
    };

    /** Advance the state.
        N.B. This should only be called by the audio thread.
        @param SyncRange    The current SyncRange. Used to sync launch positions to.
                            A playing handle runs on its monotonic beats, so if the
                            Edit position jumps (a relocate, stop-move-play or loop
                            wrap) it carries on from where it was.
        @returns            The unlooped Edit beat range split if there are
                            different play/stop states.
        [[ audio_thread ]]
    */
    SplitStatus advance (const SyncRange&);

    //==============================================================================
    /** Returns the Edit beat range this has been playing for: from the beat it
        would have started at to reach where it is now, to the current Edit
        position. An Edit position jump moves its start with it.
        N.B. The length is unlooped.
    */
    std::optional<BeatRange> getPlayedRange() const;

    /** Returns the monotonic beat range this has been playing for.
        N.B. This is really only useful for syncing to other timeline events. Unlike
        getPlayedRange() it's unaffected by Edit position jumps.
    */
    std::optional<MonotonicBeatRange> getPlayedMonotonicRange() const;

    /** @internal
        The range last played before stopping, as a start beat and the length of
        time it played for, which Edit position jumps don't change.
    */
    std::optional<BeatRange> getLastPlayedRange() const;

    //==============================================================================
    /** A change of play state, at the exact beat the audio thread made it. */
    struct Event
    {
        enum class Type : char
        {
            started,    /**< Started playing. A relaunch or repeat is a stop and then a start. */
            stopped     /**< Stopped playing. */
        };

        Type type;
        BeatPosition editBeat;          /**< The Edit beat it happened on. */
        MonotonicBeat monotonicBeat;    /**< The monotonic beat it happened on. */

        /** For a start, the monotonic beat its playback is in phase with. This is
            monotonicBeat unless it carried on from another handle (a legato launch)
            or was first seen after its launch position.
            For a stop, the monotonic beat it started playing from.
        */
        MonotonicBeat playStart;
    };

    /** The number of events kept for readEvents(). */
    static constexpr std::uint64_t maxNumEvents = 8;

    /** Returns the sequence number the next event will have. Pass it to
        readEvents() to read only the events that happen from now on.
        Like readEvents(), this starts keeping events if nothing has asked yet.
    */
    std::uint64_t getNextEventSequence();

    /** Calls a function with each event from a sequence number on, oldest first,
        and moves the sequence number on past them, ready for the next call.
        This never blocks the audio thread and keeps no record of its callers, so
        any number of them can read, each with its own sequence number, on any
        thread except the audio thread.

        Events are only kept once something has called this or getNextEventSequence(),
        so handles that nothing reads cost nothing. If it was already playing then,
        the first block after that adds a start event for the play it's in the middle
        of, with that play's start beats, so the first read doesn't miss it.

        @returns false if events were missed because more than maxNumEvents happened
                 since the last read. The missed events are always before the first
                 one this call reads. The current state getters say where it is now.
    */
    bool readEvents (std::uint64_t& nextSequence, const std::function<void (const Event&)>&);

private:
    //==============================================================================
    // audio-write, message-read
    std::atomic<PlayState> currentPlayState { PlayState::stopped };

    //==============================================================================
    // audio-write, message-read
    static_assert (std::is_trivially_copyable_v<std::optional<BeatRange>>);
    crill::seqlock_object<std::optional<BeatRange>> previouslyPlayedRange;

    //==============================================================================
    // audio-write/read, message-read
    struct CurrentState
    {
        BeatPosition startBeat;
        MonotonicBeat startMonotonicBeat;
        BeatDuration duration;      // monotonic
        BeatPosition editEnd;       // the end of the last block played
    };
    static_assert (std::is_trivially_copyable_v<std::optional<CurrentState>>);

    crill::seqlock_object<std::optional<CurrentState>> currentState;
    crill::seqlock_object<std::optional<BeatDuration>> loopDuration;

    //==============================================================================
    // message-write, audio-read/write
    struct NextState
    {
        QueueState queuedState;
        std::optional<MonotonicBeat> queuedPosition;
        std::optional<CurrentState> stateToSyncFrom;    // a legato launch's state to carry on from
    };
    static_assert (std::is_trivially_copyable_v<NextState>);

    std::optional<NextState> nextState;
    mutable crill::spin_mutex nextStateMutex;

    void pushNextState (NextState);
    std::optional<NextState> peekNextState() const;

    //==============================================================================
    // audio-write/read, message-read/write
    std::atomic<double> nudgeBeats { 0.0 };

    //==============================================================================
    // audio-write, any-read
    struct EventSlot
    {
        std::uint64_t sequence = 0;
        Event event {};
    };

    static_assert (std::is_trivially_copyable_v<EventSlot>);

    struct EventHistory
    {
        std::array<crill::seqlock_object<EventSlot>, (size_t) maxNumEvents> slots;
        std::atomic<std::uint64_t> numEventsWritten { 0 };
        bool hasStartedPlay = false;    // audio-only
    };

    // Owns a pointer that can be set atomically, which a unique_ptr can't be
    struct AtomicOwner
    {
        AtomicOwner() = default;
        AtomicOwner (const AtomicOwner&) = delete;
        ~AtomicOwner()  { delete pointer.load(); }

        std::atomic<EventHistory*> pointer { nullptr };
    };

    // Created by the first reader and kept until the handle is deleted
    AtomicOwner eventHistory;

    EventHistory& getOrCreateEventHistory();
    static void pushEvent (EventHistory*, Event);

    static std::optional<BeatRange> getPlayedRange (const std::optional<CurrentState>&);
    static std::optional<BeatRange> getMonotonicLengthPlayedRange (const std::optional<CurrentState>&,
                                                                   BeatDuration playedThisBlock = {});
};

} // namespace tracktion::inline engine
