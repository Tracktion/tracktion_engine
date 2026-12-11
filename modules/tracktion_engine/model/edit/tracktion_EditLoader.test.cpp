/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_EDIT_LOADER

#include "../../../3rd_party/doctest/tracktion_doctest.hpp"
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>

namespace tracktion::inline engine
{

TEST_SUITE("tracktion_engine")
{
    TEST_CASE ("EditLoad")
    {
        auto& engine = *Engine::getEngines()[0];
        juce::TemporaryFile tempEditFile;

        // Create Edit with 100 tracks and save to file
        {
            auto edit = createEmptyEdit (engine, tempEditFile.getFile());
            edit->ensureNumberOfAudioTracks (100);
            CHECK (test_utilities::saveEditSync (*edit));
        }

        // Load the on a background thread after pre-loading the ValueTree and check it has the 100 tracks
        {
            std::unique_ptr<Edit> loadedEdit;
            std::atomic<bool> callbackFinished { false };

            auto editLoadedCallback = [&callbackFinished, &loadedEdit] (std::unique_ptr<Edit> edit)
            {
                loadedEdit = std::move (edit);
                callbackFinished = true;
            };

            Edit::Options opts
            {
                .engine = engine,
                .editState = loadValueTree (tempEditFile.getFile(), IDs::EDIT),
                .editProjectItemID = {},
                .role = Edit::forEditing
            };
            auto handle = EditLoader::loadEdit (std::move (opts), editLoadedCallback);
            CHECK (handle);

            test_utilities::runDispatchLoopUntilTrue (callbackFinished);
            CHECK (loadedEdit != nullptr);
            CHECK_EQ (getAudioTracks (*loadedEdit).size(), 100);
        }

        // Load the edit again
        {
            std::unique_ptr<Edit> loadedEdit;
            std::atomic<bool> callbackFinished { false };

            auto editLoadedCallback = [&callbackFinished, &loadedEdit] (std::unique_ptr<Edit> edit)
            {
                loadedEdit = std::move (edit);
                callbackFinished = true;
            };

            auto handle = EditLoader::loadEdit (engine, tempEditFile.getFile(), editLoadedCallback, Edit::forExamining);
            CHECK (handle);

            test_utilities::runDispatchLoopUntilTrue (callbackFinished);
            CHECK (loadedEdit != nullptr);
            CHECK_EQ (getAudioTracks (*loadedEdit).size(), 100);
        }

        // Start to load the edit but cancel it
        {
            std::unique_ptr<Edit> loadedEdit;
            std::atomic<bool> callbackFinished { false };

            auto editLoadedCallback = [&callbackFinished, &loadedEdit] (std::unique_ptr<Edit> edit)
            {
                loadedEdit = std::move (edit);
                callbackFinished = true;
            };

            auto handle = EditLoader::loadEdit (engine, tempEditFile.getFile(), editLoadedCallback, Edit::forExamining);
            CHECK (handle);
            handle.reset(); // Stop the loading

            // If we don't run the dispatch loop, Edit loading can't finish and should be cancelled before completion
            CHECK (loadedEdit == nullptr);
        }
    }

    TEST_CASE ("Failed Edit Load")
    {
        auto& engine = *Engine::getEngines()[0];

        juce::File invalidFile;
        std::atomic<bool> done { false };

        auto editLoader = EditLoader::loadEdit (engine, invalidFile, [&done] (auto) { done = true; });

        while (! done)
            std::this_thread::sleep_for (20ms);

        editLoader.reset();

    }

    TEST_CASE ("loadEditFromState with an Edit file resolves relative clip sources while loading")
    {
        auto& engine = *Engine::getEngines()[0];
        auto sinFile = graph::test_utilities::getSinFile<juce::WavAudioFormat> (44100.0, 1.0);
        REQUIRE (sinFile != nullptr);

        auto rootDir = juce::File::createTempFile ({});
        const juce::ScopeGuard cleanup { [&rootDir] { rootDir.deleteRecursively (false); } };
        auto editFile = rootDir.getChildFile ("Session").getChildFile ("Session.tracktionedit");
        auto audioFile = editFile.getSiblingFile ("Recorded").getChildFile ("take.wav");
        REQUIRE (audioFile.getParentDirectory().createDirectory());
        REQUIRE (sinFile->getFile().copyFileTo (audioFile));

        // Save an Edit with a clip stored relative to the Edit file and keep a copy of its state
        juce::ValueTree editState;

        {
            auto edit = createEmptyEdit (engine, editFile);
            edit->alwaysUseRelativePaths = true;
            edit->ensureNumberOfAudioTracks (1);
            REQUIRE (test_utilities::saveEditSync (*edit));

            auto clip = insertWaveClip (*getAudioTracks (*edit)[0], {}, audioFile,
                                        { .time = { 0_tp, 1_tp } },
                                        DeleteExistingClips::no);
            REQUIRE (clip != nullptr);
            REQUIRE (clip->getSourceFileReference().source.get()
                        == juce::String ("Recorded") + juce::File::getSeparatorString() + "take.wav");
            REQUIRE (test_utilities::saveEditSync (*edit));
            editState = edit->state.createCopy();
        }

        auto getClip = [] (Edit& edit)
        {
            auto clip = dynamic_cast<WaveAudioClip*> (getAudioTracks (edit)[0]->getClips()[0]);
            REQUIRE (clip != nullptr);
            return clip;
        };

        SUBCASE ("With the Edit file")
        {
            auto edit = loadEditFromState (engine, editState, editFile);
            REQUIRE (edit != nullptr);
            CHECK (edit->editFileRetriever() == editFile);

            auto clip = getClip (*edit);
            CHECK (clip->getSourceFileReference().getFile() == audioFile);
            CHECK (clip->getAudioFile().isValid());
            CHECK (clip->getAudioFile().getFile() == audioFile);
        }

        SUBCASE ("Without the Edit file the existing overload is unchanged")
        {
            auto edit = loadEditFromState (engine, editState);
            REQUIRE (edit != nullptr);
            CHECK (edit->editFileRetriever() == juce::File());
        }

        SUBCASE ("An empty Edit file is the same as the overload without one")
        {
            auto edit = loadEditFromState (engine, editState, juce::File());
            REQUIRE (edit != nullptr);
            CHECK (edit->editFileRetriever() == juce::File());
            CHECK (! getClip (*edit)->getAudioFile().isValid());
        }

        SUBCASE ("loadEditFromFile behaves the same as loading the state with its file")
        {
            auto edit = loadEditFromFile (engine, editFile);
            REQUIRE (edit != nullptr);
            CHECK (edit->editFileRetriever() == editFile);
            CHECK (getClip (*edit)->getAudioFile().isValid());
        }
    }
}

} // namespace tracktion::inline engine

#endif // TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_EDIT_LOADER
