/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

//==============================================================================
/**
    Contains methods for saving an Edit to a file.
*/
class EditFileOperations
{
public:
    EditFileOperations (Edit&);
    ~EditFileOperations();

    juce::File getEditFile() const;

    void save (bool warnOfFailure, bool forceSaveEvenIfNotModified, bool offerToDiscardChanges,
               std::function<void (bool)> callback = nullptr);

    void saveAs (const juce::File&, bool forceOverwriteExisting, std::function<void (bool)> callback);
    void saveAs (const juce::File& f)   { saveAs (f, false, nullptr); }
    void saveAs();

    bool writeToFile (const juce::File&, bool writeQuickBinaryVersion);

    bool saveTempVersion (bool forceSaveEvenIfUnchanged);
    void deleteTempVersion();
    juce::File getTempVersionFile() const;
    static juce::File getTempVersionOfEditFile (const juce::File&);
    static void updateEditFiles();

    juce::Time getTimeOfLastSave() const    { return timeOfLastSave; }

private:
    Edit& edit;
    juce::ValueTree state;

    struct SharedDataPimpl;
    std::unique_ptr<SharedDataPimpl> sharedDataPimpl;

    juce::Time& timeOfLastSave;
    EditSnapshot::Ptr& editSnapshot;
};

//==============================================================================
/** Loads an edit from a file, ready for playback / editing */
std::unique_ptr<Edit> loadEditFromFile (Engine&, const juce::File&,
                                        Edit::EditRole role = Edit::EditRole::forEditing,
                                        Edit::LoadContext* = nullptr);

/** Loads an edit from a ValueTree, ready for playback / editing */
std::unique_ptr<Edit> loadEditFromState (Engine&, const juce::ValueTree&,
                                         Edit::EditRole role = Edit::EditRole::forEditing,
                                         Edit::LoadContext* = nullptr);

/** Loads an edit from a ValueTree, ready for playback / editing, as if it had been loaded from editFile.
    The Edit's editFileRetriever returns editFile, so clip sources stored relative to it are
    resolved as the Edit loads. Use this when the state came from (or will be saved to) a file,
    e.g. to restore a snapshot of a saved Edit. The file doesn't have to exist.
    An empty editFile behaves like the overload without one: the Edit finds its file
    from its ProjectItem.
*/
std::unique_ptr<Edit> loadEditFromState (Engine&, const juce::ValueTree&, const juce::File& editFile,
                                         Edit::EditRole role = Edit::EditRole::forEditing,
                                         Edit::LoadContext* = nullptr);

/** Creates a new edit for a file, ready for playback / editing */
std::unique_ptr<Edit> createEmptyEdit (Engine&, const juce::File&);

/** Uses the ProjectManager to find an Edit file and load it as a ValueTree. */
juce::ValueTree loadEditFromProjectManager (ProjectManager&, ProjectItemRef);

/** Uses the ProjectManager to find an Edit file and open it.
    If the ref is ID-based, looks up via ProjectManager.
    If the ref is path-based with an owner project, resolves the file directly.
*/
std::unique_ptr<Edit> loadEditForExamining (ProjectManager&, ProjectItemRef,
                                            Edit::EditRole role = Edit::EditRole::forExamining,
                                            Edit::LoadContext* = nullptr);

/** Legacy, will be deprecated soon. Use version that returns an edit.
    Loads a ValueTree from a file to load an Edit.
    If the file is empty, a new Edit state will be created with the given ProjectItemID.
*/
juce::ValueTree loadEditFromFile (Engine&, const juce::File&, ProjectItemRef);

/** Legacy, will be deprecated soon. Use version that returns an edit.
    Creates an empty Edit with no project. */
juce::ValueTree createEmptyEdit (Engine&);

/** Converts old edit formats to the latest structure */
juce::ValueTree updateLegacyEdit (const juce::ValueTree&);

/** Converts old edit formats to the latest structure */
void updateLegacyEdit (juce::XmlElement& editXML);


} // namespace tracktion::inline engine
