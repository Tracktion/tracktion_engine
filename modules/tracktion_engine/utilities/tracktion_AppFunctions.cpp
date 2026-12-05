/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

namespace AppFunctions
{
    inline UIBehaviour& getCurrentUIBehaviour()
    {
        auto e = Engine::getEngines()[0];
        jassert (e != nullptr);
        return e->getUIBehaviour();
    }

    inline PropertyStorage& getCurrentPropertyStorage()
    {
        auto e = Engine::getEngines()[0];
        jassert (e != nullptr);
        return e->getPropertyStorage();
    }

    inline Edit* getCurrentlyFocusedEdit()
    {
        if (auto e = getCurrentUIBehaviour().getCurrentlyFocusedEdit())
            return e;

        return nullptr;
    }

    inline TransportControl* getActiveTransport()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            return &ed->getTransport();

        return {};
    }

    inline SelectionManager* getCurrentlyFocusedSelectionManagerWithValidEdit()
    {
        if (auto sm = getCurrentUIBehaviour().getCurrentlyFocusedSelectionManager())
            if (sm->edit != nullptr)
                return sm;

        return nullptr;
    }

    inline SelectableList getSelectedItems()
    {
        SelectableList items;

        if (auto ed = getCurrentlyFocusedEdit())
            for (SelectionManager::Iterator sm; sm.next();)
                if (sm->getEdit() == ed)
                    for (auto s : sm->getSelectedObjects())
                        items.addIfNotAlreadyThere (s);

        return items;
    }

    bool pasteIntoProject (Project& p)
    {
        if (auto content = Clipboard::getInstance()->getContentWithType<Clipboard::ProjectItems>())
            return content->pasteIntoProject (p);

        return false;
    }

    inline void nudgeSelected (const juce::String& commandDesc)
    {
        getCurrentUIBehaviour().nudgeSelected (commandDesc);
    }

    inline void zoomHorizontal (float increment)
    {
        getCurrentUIBehaviour().zoomHorizontal (increment);
    }

    inline void zoomVertical (float amount)
    {
        getCurrentUIBehaviour().zoomVertical (amount);
    }

    void cut()
    {
        auto& ui = getCurrentUIBehaviour();

        if (auto sm = ui.getCurrentlyFocusedSelectionManager())
            if (sm->cutSelected())
                ui.showInfoMessage (TRANS("Copied to clipboard"));
    }

    void copy()
    {
        auto& ui = getCurrentUIBehaviour();

        if (auto sm = ui.getCurrentlyFocusedSelectionManager())
            if (sm->copySelected())
                ui.showInfoMessage (TRANS("Copied to clipboard"));
    }

    void paste()
    {
        auto& ui = getCurrentUIBehaviour();

        if (ui.paste (*Clipboard::getInstance()))
            return;

        if (auto p = ui.getCurrentlyFocusedProject())
            if (pasteIntoProject (*p))
                return;

        ui.showWarningMessage (TRANS("No suitable target for pasting the items on the clipboard!"));
    }

    void insertPaste()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
            if (sm->insertPoint != nullptr)
                if (auto clips = Clipboard::getInstance()->getContentWithType<Clipboard::Clips>())
                    clips->pasteInsertingAtCursorPos (*sm->getEdit(), *sm->insertPoint, *sm);
    }

    void deleteSelected()
    {
        if (! juce::Component::isMouseButtonDownAnywhere())
            if (auto sm = getCurrentUIBehaviour().getCurrentlyFocusedSelectionManager())
                sm->deleteSelected();
    }

    void deleteRegion()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            if (sm->containsType<Track>())
                deleteRegionOfTracks (*sm->getEdit(), getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), true, CloseGap::no, sm);
            else
                deleteRegionOfSelectedClips (*sm, getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), CloseGap::no, false);
        }
    }

    void deleteRegionAndCloseGapFromSelected()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            if (sm->containsType<Track>())
                deleteRegionOfTracks (*sm->getEdit(), getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), true, CloseGap::yes, sm);
            else
                deleteRegionOfSelectedClips (*sm, getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), CloseGap::yes, false);
        }
    }

    void deleteRegionAndCloseGap()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            if (sm->containsType<Track>())
                deleteRegionOfTracks (*sm->getEdit(), getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), true, CloseGap::yes, sm);
            else
                deleteRegionOfSelectedClips (*sm, getCurrentUIBehaviour().getEditingRange (*sm->getEdit()), CloseGap::yes, true);
        }
    }

    void goToStart()
    {
        if (auto transport = getActiveTransport())
        {
            toStart (*transport, getSelectedItems());
            transport->startPosition = transport->getPosition();
        }
    }

    void goToEnd()
    {
        if (auto transport = getActiveTransport())
        {
            toEnd (*transport, getSelectedItems());
            transport->startPosition = transport->getPosition();
        }
    }

    void markIn (bool forceAtCursor)
    {
        if (auto transport = getActiveTransport())
            transport->setLoopIn  (forceAtCursor ? transport->position.get()
                                                 : getCurrentUIBehaviour().getEditingPosition (transport->edit));
    }

    void markOut (bool forceAtCursor)
    {
        if (auto transport = getActiveTransport())
            transport->setLoopOut  (forceAtCursor ? transport->position.get()
                                                  : getCurrentUIBehaviour().getEditingPosition (transport->edit));
    }

    void start()
    {
        if (auto edit = getCurrentlyFocusedEdit())
            edit->getTransport().play (true);
    }

    void stop()
    {
        if (auto transport = getActiveTransport())
        {
            if (transport->isPlaying())
            {
                transport->stop (false, false, true);
            }
            else
            {
                transport->startPosition = 0_tp;
                transport->setPosition (0_tp);
            }
        }
    }

    void startStopPlay()
    {
        if (auto transport = getActiveTransport())
        {
            if (transport->isPlaying())
            {
                stop();
            }
            else
            {
                if (getCurrentPropertyStorage().getProperty (SettingID::resetCursorOnPlay))
                    transport->playFromStart (true);
                else
                    transport->play (true);
            }
        }
    }

    void continueStopPlay()
    {
        if (auto transport = getActiveTransport())
        {
            if (transport->isPlaying())
                stop();
            else
                transport->play (true);
        }
    }

    void record()
    {
        if (auto transport = getActiveTransport())
        {
            const bool wasRecording = transport->isRecording();

            if (wasRecording)
            {
                transport->stop (false, false);
            }
            else
            {
                getCurrentUIBehaviour().stopPreviewPlayback();

                if (! transport->isPlaying())
                    if (getCurrentPropertyStorage().getProperty (SettingID::resetCursorOnPlay))
                        transport->setPosition (transport->startPosition);

                transport->record (true, true);
            }
        }
    }

    void toggleTimecode()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->toggleTimecodeMode();
    }

    void toggleLoop()
    {
        if (auto tc = getActiveTransport())
            tc->looping = ! tc->looping;
    }

    void togglePunch()
    {
        if (auto ed = getCurrentlyFocusedEdit())
        {
            if (ed->getTransport().isRecording())
                ed->getTransport().stop (false, false);

            ed->recordingPunchInOut = ! ed->recordingPunchInOut;
        }
    }

    void toggleSnap()
    {
        if (auto tc = getActiveTransport())
            tc->snapToTimecode = ! tc->snapToTimecode;
    }

    void toggleClick()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->clickTrackEnabled = ! ed->clickTrackEnabled;
    }

    void toggleMidiChase()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->enableTimecodeSync (! ed->isTimecodeSyncEnabled());
    }

    void tabBack()
    {
        if (auto transport = getActiveTransport())
            tabBack (*transport);
    }

    void tabForward()
    {
        if (auto transport = getActiveTransport())
            tabForward (*transport);
    }

    void nudgeUp()      { nudgeSelected ("up"); }
    void nudgeDown()    { nudgeSelected ("down"); }
    void nudgeLeft()    { nudgeSelected ("left"); }
    void nudgeRight()   { nudgeSelected ("right"); }

    void zoomIn()       { zoomHorizontal (0.2f); }
    void zoomOut()      { zoomHorizontal (-0.2f); }

    void scrollTracksUp()
    {
        getCurrentUIBehaviour().scrollTracksUp();
    }

    void scrollTracksDown()
    {
        getCurrentUIBehaviour().scrollTracksDown();
    }

    void scrollTracksLeft()
    {
        getCurrentUIBehaviour().scrollTracksLeft();
    }

    void scrollTracksRight()
    {
        getCurrentUIBehaviour().scrollTracksRight();
    }

    void toggleEndToEnd()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->playInStopEnabled = ! ed->playInStopEnabled;
    }

    void saveEdit()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            EditFileOperations (*ed).save (true, true, false);
    }

    void saveEditAs()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            EditFileOperations (*ed).saveAs();
    }

    void armOrDisarmAllInputs()
    {
        if (auto ed = getCurrentlyFocusedEdit())
        {
            int numArmed = 0;
            int numDisarmed = 0;

            for (auto in : ed->getAllInputDevices())
            {
                if (isAttached (*in))
                {
                    for (auto t : getTargetTracks (*in))
                    {
                        if (in->isRecordingEnabled (t->itemID))
                            ++numArmed;
                        else
                            ++numDisarmed;
                    }
                }
            }

            for (auto in : ed->getAllInputDevices())
                if (isAttached (*in))
                    for (auto t : getTargetTracks (*in))
                        in->setRecordingEnabled (t->itemID, numArmed <= numDisarmed);
        }
    }

    void goToMarkIn()
    {
        if (auto transport = getActiveTransport())
            transport->setPosition (transport->getLoopRange().getStart());
    }

    void goToMarkOut()
    {
        if (auto transport = getActiveTransport())
            transport->setPosition (transport->getLoopRange().getEnd());
    }

    void zoomToSelection()
    {
        getCurrentUIBehaviour().zoomToSelection();
    }

    void zoomTracksIn()     { zoomVertical (1.1f); }
    void zoomTracksOut()    { zoomVertical (1.0f / 1.1f); }

    void zoomToFitHorizontally()
    {
        getCurrentUIBehaviour().zoomToFitHorizontally();
    }

    void zoomToFitVertically()
    {
        getCurrentUIBehaviour().zoomToFitVertically();
    }

    void zoomToFitAll()
    {
        zoomToFitHorizontally();
        zoomToFitVertically();
    }

    void moveToNextMarker()
    {
        if (auto transport = getActiveTransport())
            if (auto clip = transport->edit.getMarkerManager().getNextMarker (transport->getPosition()))
                transport->jumpTo (clip->getPosition().getStart());
    }

    void moveToPrevMarker()
    {
        if (auto transport = getActiveTransport())
            if (auto clip = transport->edit.getMarkerManager().getPrevMarker (transport->getPosition()))
                transport->jumpTo (clip->getPosition().getStart());
    }

    void redo()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->redo();
    }

    void undo()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->undo();
    }

    void toggleScroll()
    {
        getCurrentUIBehaviour().toggleScroll();
    }

    bool isScrolling()
    {
        return getCurrentUIBehaviour().isScrolling();
    }

    void stopRecordingAndDiscard()
    {
        if (auto transport = getActiveTransport())
            transport->stop (true, false);
    }

    void stopRecordingAndRestart()
    {
        if (auto transport = getActiveTransport())
        {
            if (transport->isRecording())
            {
                transport->stop (true, true);
                transport->record (true, true);
            }
        }
    }

    void insertTempoChange()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            auto& edit = *sm->getEdit();
            auto& tempoSequence = edit.tempoSequence;

            if (tempoSequence.getNumTempos() >= 128)
            {
                edit.engine.getUIBehaviour().showWarningAlert (TRANS("Can't insert tempo"),
                                                               TRANS("There are already too many tempos in this edit!"));
            }
            else
            {
                auto nearestBeat = TimecodeSnapType::get1BeatSnapType()
                                     .roundTimeNearest (getCurrentUIBehaviour().getEditingPosition (edit), tempoSequence);

                if (auto newTempo = tempoSequence.insertTempo (nearestBeat))
                    sm->selectOnly (*newTempo);
                else
                    edit.engine.getUIBehaviour().showWarningMessage (TRANS("Tempo changes must be further than 1 beat apart") + "...");
            }
        }
    }

    void insertPitchChange()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
            if (auto newPitch = sm->getEdit()->pitchSequence.insertPitch (getCurrentUIBehaviour().getEditingPosition (*sm->getEdit())))
                sm->selectOnly (*newPitch);
    }

    void insertTimeSigChange()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            auto& edit = *sm->getEdit();
            auto& tempoSequence = edit.tempoSequence;

            if (tempoSequence.getNumTimeSigs() >= 128)
            {
                edit.engine.getUIBehaviour().showWarningAlert (TRANS("Can't insert time signature"),
                                                               TRANS("There are already too many time signatures in this edit!"));
            }
            else
            {
                // A time signature change starts a new bar, so it goes in at the nearest barline
                auto time = getCurrentUIBehaviour().getEditingPosition (edit);
                auto barsBeats = tempoSequence.toBarsAndBeats (time);
                auto numerator = tempoSequence.getTimeSigAt (time).numerator.get();
                auto bar = barsBeats.bars + (barsBeats.beats.inBeats() * 2.0 >= numerator ? 1 : 0);
                auto nearestBar = tempoSequence.toTime (tempo::BarsAndBeats { bar, {} });

                if (auto newTempo = tempoSequence.insertTimeSig (nearestBar))
                    sm->selectOnly (*newTempo);
                else
                    edit.engine.getUIBehaviour().showWarningMessage (TRANS("Time signature changes must be further than 1 beat apart")+ "...");
            }
        }
    }

    void insertChord()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            auto& edit = *sm->getEdit();

            if (auto ct = edit.getChordTrack())
            {
                const auto start = edit.getTransport().getPosition();
                auto& tempo = edit.tempoSequence.getTempoAt (start);
                auto approxOneBarLength = TimeDuration::fromSeconds (tempo.getMatchingTimeSig().numerator * tempo.getApproxBeatLength().inSeconds());

                ct->insertNewClip (TrackItem::Type::chord, { start, start + approxOneBarLength }, sm);
            }
        }
    }

    void showHideVideo()
    {
        getCurrentUIBehaviour().showHideVideo();
    }

    void showHideMixer (bool fs)
    {
        getCurrentUIBehaviour().showHideMixer (fs);
    }

    void showHideMidiEditor (bool fs)
    {
        getCurrentUIBehaviour().showHideMidiEditor (fs);
    }

    void showHideTrackEditor (bool zoom)
    {
        getCurrentUIBehaviour().showHideTrackEditor (zoom);
    }

    void showHideBrowser()
    {
        getCurrentUIBehaviour().showHideBrowser();
    }

    void showHideActions()
    {
        getCurrentUIBehaviour().showHideActions();
    }

    void showHideAllPanes()
    {
        getCurrentUIBehaviour().showHideAllPanes();
    }

    void performUserAction (int a)
    {
        getCurrentUIBehaviour().performUserAction (a);
    }

    void split()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            auto selected = sm->getSelectedObjects();
            selected.mergeArray (splitClips (getCurrentUIBehaviour().getAssociatedClipsToEdit (selected),
                                             getCurrentUIBehaviour().getEditingPosition (*sm->getEdit())));
            sm->select (selected);
        }
    }

    void toggleAutomationReadMode()
    {
        if (auto ed = getCurrentlyFocusedEdit())
        {
            auto& arm = ed->getAutomationRecordManager();
            arm.setReadingAutomation (! arm.isReadingAutomation());
        }
    }

    void toggleAutomationWriteMode()
    {
        if (auto ed = getCurrentlyFocusedEdit())
            ed->getAutomationRecordManager().toggleWriteAutomationMode();
    }

    void showHideBigMeters()
    {
        auto& ui = getCurrentUIBehaviour();
        ui.setBigInputMetersMode (! ui.getBigInputMetersMode());
    }

    void showHideInputs()
    {
        getCurrentUIBehaviour().showHideInputs();
    }

    void showHideOutputs()
    {
        getCurrentUIBehaviour().showHideOutputs();
    }

    void showProjectScreen()    { getCurrentUIBehaviour().showProjectScreen(); }
    void showSettingsScreen()   { getCurrentUIBehaviour().showSettingsScreen(); }
    void showEditScreen()       { getCurrentUIBehaviour().showEditScreen(); }

    void resetOverloads()
    {
        getCurrentUIBehaviour().resetOverloads();
    }

    void resetPeaks()
    {
        getCurrentUIBehaviour().resetPeaks();
    }

    void toggleTrackFreeze()
    {
        if (auto sm = getCurrentlyFocusedSelectionManagerWithValidEdit())
        {
            auto tracks = sm->getItemsOfType<AudioTrack>();

            int freezeCount = 0;

            for (auto t : tracks)
                if (t->isFrozen (Track::anyFreeze))
                    freezeCount++;

            if (freezeCount == 0)
            {
                juce::StringArray errors;

                for (auto t : tracks)
                    if (! t->isFrozen (Track::anyFreeze))
                        if (auto r = t->setFrozen (true, Track::individualFreeze); r.failed())
                            errors.add (r.getErrorMessage());

                if (! errors.isEmpty())
                    getCurrentUIBehaviour().showWarningMessage (errors.joinIntoString ("\n\n"));
            }
            else
            {
                for (auto t : tracks)
                {
                    if (t->isFrozen (Track::groupFreeze))
                        t->unfreeze (Track::groupFreeze);
                    else if (t->isFrozen (Track::individualFreeze))
                        t->unfreeze (Track::individualFreeze);
                }
            }
        }
    }
}

} // namespace tracktion::inline engine
