/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#include "tracktion_LaunchHandle.h"

namespace tracktion::inline engine
{

//==============================================================================
LaunchHandle::LaunchHandle (const LaunchHandle& o)
{
    currentState.store (o.currentState.load());
}

LaunchHandle::~LaunchHandle()
{
    delete eventHistory.load();
}

LaunchHandle::PlayState LaunchHandle::getPlayingStatus() const
{
    return currentPlayState.load (std::memory_order_acquire);
}

std::optional<LaunchHandle::QueueState> LaunchHandle::getQueuedStatus() const
{
    const auto next = peekNextState();
    return next ? std::optional (next->queuedState) : std::nullopt;
}

std::optional<MonotonicBeat> LaunchHandle::getQueuedEventPosition() const
{
    const auto next = peekNextState();
    return next ? next->queuedPosition : std::nullopt;
}

void LaunchHandle::play (std::optional<MonotonicBeat> pos)
{
    pushNextState ({ QueueState::playQueued, pos, std::nullopt });
}

void LaunchHandle::playSynced (const LaunchHandle& otherHandle, std::optional<MonotonicBeat> pos)
{
    pushNextState ({ QueueState::playQueued, pos, otherHandle.currentState.load() });
}

void LaunchHandle::setLooping (std::optional<BeatDuration> duration)
{
    loopDuration.store (duration);
}

void LaunchHandle::nudge (BeatDuration duration)
{
    if (currentPlayState.load (std::memory_order_acquire) != PlayState::playing)
        return;

   #if __APPLE__ && __clang_major__ < 16
    double expected = nudgeBeats.load (std::memory_order_acquire);
    while (nudgeBeats.compare_exchange_weak (expected, expected + duration.inBeats()))
        ;
   #else
    nudgeBeats.fetch_add (duration.inBeats(), std::memory_order_acq_rel);
   #endif
}

void LaunchHandle::stop (std::optional<MonotonicBeat> pos)
{
    // Under the lock, rather than peeking at the queued state, which reports
    // nothing queued whilst the audio thread holds the lock and so can miss
    // the play to cancel
    const std::scoped_lock sl (nextStateMutex);

    if (currentPlayState.load (std::memory_order_acquire) == PlayState::stopped)
    {
        // Not playing, so cancel a queued play rather than queue a stop
        if (nextState && nextState->queuedState == QueueState::playQueued)
            nextState = std::nullopt;

        return;
    }

    nextState = NextState { QueueState::stopQueued, pos, std::nullopt };
}

bool LaunchHandle::stopAtEndOfPlay (MonotonicBeat pos)
{
    const std::scoped_lock sl (nextStateMutex);

    if (currentPlayState.load (std::memory_order_acquire) == PlayState::stopped)
        return false;

    // A relaunch is queued: the user has chosen what happens next
    if (nextState && nextState->queuedState == QueueState::playQueued)
        return false;

    // A stop queued for later happens here instead, without a follow action
    const bool alreadyStopping = nextState.has_value();
    nextState = NextState { QueueState::stopQueued, pos, std::nullopt };

    return ! alreadyStopping;
}

std::optional<BeatRange> LaunchHandle::getPlayedRange() const
{
    return getPlayedRange (currentState.load());
}

std::optional<BeatRange> LaunchHandle::getPlayedRange (const std::optional<CurrentState>& c)
{
    if (c)
        return BeatRange::between (c->startBeat, std::max (c->startBeat, c->editEnd));

    return {};
}

std::optional<BeatRange> LaunchHandle::getMonotonicLengthPlayedRange (const std::optional<CurrentState>& c,
                                                                     BeatDuration playedThisBlock)
{
    // The state's duration only goes up to the end of the last block, so a stop or
    // relaunch part way through a block adds the part of the block played before it
    if (c)
        return BeatRange (c->startBeat, c->duration + playedThisBlock);

    return {};
}

std::optional<MonotonicBeatRange> LaunchHandle::getPlayedMonotonicRange() const
{
    if (auto c = currentState.load())
        return MonotonicBeatRange { BeatRange (c->startMonotonicBeat.v, c->duration) };

    return {};
}

std::optional<BeatRange> LaunchHandle::getLastPlayedRange() const
{
    return previouslyPlayedRange.load();
}

auto LaunchHandle::advance (const SyncRange& syncRange) -> SplitStatus
{
    const auto blockEditBeatRange = getBeatRange (syncRange);
    const auto blockMonotonicBeatRange = getMonotonicBeatRange (syncRange);
    const auto duration = blockMonotonicBeatRange.v.getLength();

    const auto playState = currentPlayState.load (std::memory_order_acquire);

    std::optional<NextState> ns;

    const std::unique_lock sl (nextStateMutex, std::try_to_lock); // Keep this lock alive for the block

    if (sl.owns_lock() && nextState.has_value())
        ns = *nextState;

    auto clearNextState = [&]
                          {
                              // If ns has a value, nextState must be locked
                              if (ns.has_value())
                                  nextState = std::nullopt;
                          };

    std::optional<QueueState> queuedState       = ns ? std::optional (ns->queuedState) : std::nullopt;
    std::optional<MonotonicBeat> queuedPosition = ns ? std::optional (ns->queuedPosition) : std::nullopt;
    std::optional<CurrentState> syncFrom        = ns ? ns->stateToSyncFrom : std::nullopt;

    auto cs = currentState.load();
    const auto history = eventHistory.load (std::memory_order_acquire);

    // The first block that sees a new history starts it with the play it's part way through
    if (history && ! history->hasStartedPlay)
    {
        history->hasStartedPlay = true;

        if (playState == PlayState::playing && cs)
            pushEvent (history, { Event::Type::started, cs->startBeat, cs->startMonotonicBeat, cs->startMonotonicBeat });
    }

    // Records a change of play state part way in to this block, for readEvents()
    auto pushStopped = [&] (BeatDuration intoBlock)
    {
        if (playState != PlayState::playing)
            return;

        const auto beat = MonotonicBeat { blockMonotonicBeatRange.v.getStart() + intoBlock };
        pushEvent (history, { Event::Type::stopped, blockEditBeatRange.getStart() + intoBlock, beat,
                              cs ? cs->startMonotonicBeat : beat });
    };

    auto pushStarted = [&] (BeatDuration intoBlock, std::optional<MonotonicBeat> playStart)
    {
        const auto beat = MonotonicBeat { blockMonotonicBeatRange.v.getStart() + intoBlock };
        pushEvent (history, { Event::Type::started, blockEditBeatRange.getStart() + intoBlock, beat,
                              playStart.value_or (beat) });
    };

    // Playhead isn't moving so just apply stop queued states straight away
    if (duration == 0_bd)
    {
        SplitStatus splitStatus;

        if (queuedState == QueueState::stopQueued)
        {
            splitStatus.playing1 = false;

            if (cs)
                previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs));

            currentState.store (std::nullopt);
            pushStopped (0_bd);
            currentPlayState.store (PlayState::stopped, std::memory_order_release);
            clearNextState();
        }

        return splitStatus;
    }

    // The Edit beat a monotonic beat falls on, as this block is played
    auto toEditBeat = [&] (MonotonicBeat b)
    {
        return blockEditBeatRange.getStart() - (blockMonotonicBeatRange.v.getStart() - b.v);
    };

    // Launched clips run on the monotonic clock, so an Edit position jump (a relocate,
    // stop-move-play or arrangement loop wrap) doesn't change what they play. Their
    // start is kept at the Edit beat they'd have started on for this block, which only
    // moves on a jump (the threshold stops rounding moving it, which would retrigger the clip)
    if (playState == PlayState::playing && cs)
        if (const auto startBeat = toEditBeat (cs->startMonotonicBeat);
            std::abs ((startBeat - cs->startBeat).inBeats()) > 0.0001)
            cs->startBeat = startBeat;

    SplitStatus splitStatus;

    auto continuePlayingOrStopped = [&]
    {
        splitStatus.playing1 = playState == PlayState::playing;
        splitStatus.range1 = blockEditBeatRange;
        splitStatus.playStartTime1 = cs ? std::optional (cs->startBeat)
                                        : std::nullopt;

        if (cs)
        {
            if (auto nudge = BeatDuration::fromBeats (nudgeBeats.exchange (0.0, std::memory_order_acq_rel));
                abs (nudge) > 0.01_bd)
            {
                const auto originalDuration = cs->duration;
                cs->duration            = std::max (cs->duration + nudge, 0_bd);

                const auto actualNudge = cs->duration - originalDuration;
                cs->startBeat           = cs->startBeat - actualNudge;
                cs->startMonotonicBeat  = { cs->startMonotonicBeat.v - actualNudge };
            }

            cs->duration = cs->duration + duration;
            cs->editEnd = blockEditBeatRange.getEnd();
            currentState.store (cs);
        }

        // Apply repeat looping
        if (playState == PlayState::stopped)
            return;

        if (splitStatus.isSplit)
            return;

        if (auto ld = loopDuration.load())
        {
            const auto elapsedBeats = blockEditBeatRange.getEnd() - *splitStatus.playStartTime1;

            if (elapsedBeats <= *ld)
                return;

            if (elapsedBeats > (*ld + duration))
                return;

            const auto secondSplitLength    = BeatDuration::fromBeats (std::fmod (elapsedBeats.inBeats(), ld->inBeats()));
            const auto firstSplitLength     = duration - secondSplitLength;

            splitStatus.playing1 = true;
            splitStatus.range1 = blockEditBeatRange.withLength (firstSplitLength);
            splitStatus.playing2 = true;
            splitStatus.range2 = BeatRange (splitStatus.range1.getEnd(), secondSplitLength);
            splitStatus.playStartTime2 = splitStatus.range2.getStart();
            splitStatus.isSplit = true;

            pushStopped (firstSplitLength);
            pushStarted (firstSplitLength, std::nullopt);
            currentState.store (CurrentState
                                {
                                    *splitStatus.playStartTime2,
                                    MonotonicBeat { blockMonotonicBeatRange.v.getStart() + firstSplitLength },
                                    secondSplitLength,
                                    blockEditBeatRange.getEnd()
                                });
        }
    };

    // Check if we need to change state
    if (queuedState)
    {
        switch (*queuedState)
        {
            case QueueState::playQueued:
            {
                if (queuedPosition)
                {
                    if (queuedPosition->v <= blockMonotonicBeatRange.v.getStart())
                    {
                        // Try and sync from another state first
                        if (syncFrom)
                        {
                            // Carry on from the other state's start, playing for the whole block
                            splitStatus.playing1 = true;
                            splitStatus.range1 = blockEditBeatRange;
                            splitStatus.playStartTime1 = toEditBeat (syncFrom->startMonotonicBeat);

                            currentState.store (CurrentState
                                                {
                                                    toEditBeat (syncFrom->startMonotonicBeat),
                                                    syncFrom->startMonotonicBeat,
                                                    blockMonotonicBeatRange.v.getEnd() - syncFrom->startMonotonicBeat.v,
                                                    blockEditBeatRange.getEnd()
                                                });
                            pushStopped (0_bd);
                            pushStarted (0_bd, syncFrom->startMonotonicBeat);
                            currentPlayState.store (PlayState::playing, std::memory_order_release);
                        }
                        else
                        {
                            if (cs)
                                previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs));

                            const auto numBeatsSinceLaunch = blockMonotonicBeatRange.v.getEnd() - queuedPosition->v;

                            // Seen after its launch position, so play in phase with it from this
                            // block, rather than from the clip's start and then jumping next block
                            splitStatus.playing1 = true;
                            splitStatus.range1 = blockEditBeatRange;
                            splitStatus.playStartTime1 = blockEditBeatRange.getEnd() - numBeatsSinceLaunch;

                            currentState.store (CurrentState
                                                {
                                                    blockEditBeatRange.getEnd() - numBeatsSinceLaunch,
                                                    *queuedPosition,
                                                    numBeatsSinceLaunch,
                                                    blockEditBeatRange.getEnd()
                                                });
                            pushStopped (0_bd);
                            pushStarted (0_bd, *queuedPosition);
                            currentPlayState.store (PlayState::playing, std::memory_order_release);
                        }

                        clearNextState();
                    }
                    else if (blockMonotonicBeatRange.v.contains (queuedPosition->v))
                    {
                        const auto firstSplitLength     = queuedPosition->v - blockMonotonicBeatRange.v.getStart();
                        const auto secondSplitLength    = blockMonotonicBeatRange.v.getEnd() - queuedPosition->v;

                        // Try and sync from another state first
                        if (syncFrom)
                        {
                            splitStatus.playing1        = playState == PlayState::playing;
                            splitStatus.range1          = blockEditBeatRange.withLength (firstSplitLength);
                            splitStatus.playStartTime1  = cs ? std::optional (cs->startBeat) : std::nullopt;
                            splitStatus.playing2        = true;
                            splitStatus.range2          = BeatRange::endingAt (blockEditBeatRange.getEnd(), secondSplitLength);
                            splitStatus.playStartTime2  = toEditBeat (syncFrom->startMonotonicBeat);
                            splitStatus.isSplit         = true;

                            currentState.store (CurrentState
                                                {
                                                    toEditBeat (syncFrom->startMonotonicBeat),
                                                    syncFrom->startMonotonicBeat,
                                                    blockMonotonicBeatRange.v.getEnd() - syncFrom->startMonotonicBeat.v,
                                                    blockEditBeatRange.getEnd()
                                                });
                            pushStopped (firstSplitLength);
                            pushStarted (firstSplitLength, syncFrom->startMonotonicBeat);
                            currentPlayState.store (PlayState::playing, std::memory_order_release);
                        }
                        else
                        {
                            splitStatus.playing1        = playState == PlayState::playing;
                            splitStatus.range1          = blockEditBeatRange.withLength (firstSplitLength);
                            splitStatus.playStartTime1  = cs ? std::optional (cs->startBeat) : std::nullopt;
                            splitStatus.playing2        = true;
                            splitStatus.range2          = BeatRange::endingAt (blockEditBeatRange.getEnd(), secondSplitLength);
                            splitStatus.playStartTime2  = splitStatus.range2.getStart();
                            splitStatus.isSplit         = true;

                            assert (! splitStatus.range1.isEmpty());
                            assert (! splitStatus.range2.isEmpty());

                            if (cs)
                                previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs, firstSplitLength));

                            currentState.store (CurrentState
                                                {
                                                    *splitStatus.playStartTime2,
                                                    *queuedPosition,
                                                    secondSplitLength,
                                                    blockEditBeatRange.getEnd()
                                                });
                            pushStopped (firstSplitLength);
                            pushStarted (firstSplitLength, std::nullopt);
                            currentPlayState.store (PlayState::playing, std::memory_order_release);
                        }

                        clearNextState();
                    }
                    else
                    {
                        continuePlayingOrStopped();
                    }
                }
                else
                {
                    splitStatus.playing1        = true;
                    splitStatus.range1          = blockEditBeatRange;
                    splitStatus.playStartTime1  = blockEditBeatRange.getStart();

                    currentState.store (CurrentState
                                        {
                                            blockEditBeatRange.getStart(),
                                            syncRange.start.monotonicBeat,
                                            duration,
                                            blockEditBeatRange.getEnd()
                                        });
                    pushStopped (0_bd);
                    pushStarted (0_bd, std::nullopt);
                    currentPlayState.store (PlayState::playing, std::memory_order_release);
                    clearNextState();
                }

                break;
            }
            case QueueState::stopQueued:
            {
                if (playState == PlayState::stopped)
                {
                    splitStatus.playing1 = false;
                    splitStatus.range1 = blockEditBeatRange;
                    splitStatus.playStartTime1 = std::nullopt;

                    currentState.store (std::nullopt);
                    clearNextState();
                }
                else if (queuedPosition)
                {
                    if (queuedPosition->v <= blockMonotonicBeatRange.v.getStart())
                    {
                        splitStatus.playing1 = false;
                        splitStatus.range1 = blockEditBeatRange;
                        splitStatus.playStartTime1 = std::nullopt;

                        if (cs)
                            previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs));

                        currentState.store (std::nullopt);
                        pushStopped (0_bd);
                        currentPlayState.store (PlayState::stopped, std::memory_order_release);
                        clearNextState();
                    }
                    else if (blockMonotonicBeatRange.v.contains (queuedPosition->v))
                    {
                        const auto firstSplitLength     = queuedPosition->v - blockMonotonicBeatRange.v.getStart();
                        const auto secondSplitLength    = blockMonotonicBeatRange.v.getEnd() - queuedPosition->v;

                        splitStatus.playing1        = playState == PlayState::playing;
                        splitStatus.range1          = blockEditBeatRange.withLength (firstSplitLength);
                        splitStatus.playStartTime1  = cs ? std::optional (cs->startBeat) : std::nullopt;
                        splitStatus.playing2        = false;
                        splitStatus.range2          = BeatRange::endingAt (blockEditBeatRange.getEnd(), secondSplitLength);
                        splitStatus.playStartTime2  = std::nullopt;
                        splitStatus.isSplit         = true;

                        assert(! splitStatus.range1.isEmpty());
                        assert(! splitStatus.range2.isEmpty());

                        if (cs)
                            previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs, firstSplitLength));

                        currentState.store (std::nullopt);
                        pushStopped (firstSplitLength);
                        currentPlayState.store (PlayState::stopped, std::memory_order_release);
                        clearNextState();
                    }
                    else
                    {
                        continuePlayingOrStopped();
                    }
                }
                else
                {
                    splitStatus.playing1        = false;
                    splitStatus.range1          = blockEditBeatRange;
                    splitStatus.playStartTime1  = std::nullopt;

                    if (cs)
                        previouslyPlayedRange.store (getMonotonicLengthPlayedRange (cs));

                    currentState.store (std::nullopt);
                    pushStopped (0_bd);
                    currentPlayState.store (PlayState::stopped, std::memory_order_release);
                    clearNextState();
                }

                break;
            }
        };
    }
    else
    {
        continuePlayingOrStopped();
    }

    return splitStatus;
}

//==============================================================================
auto LaunchHandle::getOrCreateEventHistory() -> EventHistory&
{
    if (auto history = eventHistory.load (std::memory_order_acquire))
        return *history;

    // Readers can be on any thread, so if two create one at once, only one is kept
    auto newHistory = std::make_unique<EventHistory>();
    EventHistory* expected = nullptr;

    if (eventHistory.compare_exchange_strong (expected, newHistory.get(), std::memory_order_acq_rel))
        return *newHistory.release();

    return *expected;
}

std::uint64_t LaunchHandle::getNextEventSequence()
{
    return getOrCreateEventHistory().numEventsWritten.load (std::memory_order_acquire);
}

bool LaunchHandle::readEvents (std::uint64_t& nextSequence, const std::function<void (const Event&)>& callback)
{
    auto& history = getOrCreateEventHistory();
    const auto end = history.numEventsWritten.load (std::memory_order_acquire);
    bool readAll = true;

    nextSequence = std::min (nextSequence, end);

    if (end - nextSequence > maxNumEvents)
    {
        readAll = false;
        nextSequence = end - maxNumEvents;
    }

    for (; nextSequence < end; ++nextSequence)
    {
        // The seqlock only makes a reader retry if it's read whilst being written,
        // which is when the history has wrapped all the way round to this slot
        const auto slot = history.slots[nextSequence % maxNumEvents].load();

        // Overwritten by a newer event since end was read. Stop here, so a gap only
        // ever comes before the events a call reads: the next call finds it's more
        // than maxNumEvents behind and starts from the oldest event still kept
        if (slot.sequence != nextSequence)
            break;

        callback (slot.event);
    }

    return readAll;
}

void LaunchHandle::pushEvent (EventHistory* history, Event e)
{
    if (! history)
        return;

    // Only the audio thread writes, so this doesn't need to be a read-modify-write
    const auto sequence = history->numEventsWritten.load (std::memory_order_relaxed);
    history->slots[sequence % maxNumEvents].store ({ sequence, e });
    history->numEventsWritten.store (sequence + 1, std::memory_order_release);
}

void LaunchHandle::pushNextState (NextState s)
{
    const std::scoped_lock sl (nextStateMutex);
    nextState = s;
}

std::optional<LaunchHandle::NextState> LaunchHandle::peekNextState() const
{
    if (const std::unique_lock sl (nextStateMutex, std::try_to_lock);
        sl.owns_lock() && nextState.has_value())
    {
        return *nextState;
    }

    return {};
}

} // namespace tracktion::inline engine
