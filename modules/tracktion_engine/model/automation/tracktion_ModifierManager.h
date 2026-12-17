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
    Holds the types of Modifier an Engine can create.

    The engine's own Modifiers are registered here when the Engine is created. An app
    can add its own types in the same way, and they then load, can be assigned to
    parameters and rebuild the playback graph like any other.

    Types should be registered on the message thread, before any Edits are created.

    @see Engine::getModifierManager
*/
class ModifierManager
{
public:
    ModifierManager();
    ~ModifierManager();

    /** Registers the engine's own Modifier types. Called by the Engine. */
    void initialise();

    //==============================================================================
    /** A type of Modifier that can be created for a state of a given ValueTree type. */
    struct BuiltInType
    {
        BuiltInType (const juce::Identifier& type);
        virtual ~BuiltInType();

        const juce::Identifier type;

        /** Should return a new Modifier that uses the given state. */
        virtual Modifier::Ptr create (Edit&, const juce::ValueTree&) = 0;
    };

    /** Registers a type of Modifier. Registering a type again is ignored. */
    void registerBuiltInType (std::unique_ptr<BuiltInType>);

    //==============================================================================
    template<typename Type>
    struct BuiltInTypeBase  : public ModifierManager::BuiltInType
    {
        BuiltInTypeBase (const juce::Identifier& typeToUse) : BuiltInType (typeToUse) {}
        Modifier::Ptr create (Edit& edit, const juce::ValueTree& v) override   { return new Type (edit, v); }
    };

    /** Registers a Modifier subclass, constructible from an Edit and a ValueTree, for
        states of the given ValueTree type.
    */
    template<typename Type>
    void createBuiltInType (const juce::Identifier& type)   { registerBuiltInType (std::make_unique<BuiltInTypeBase<Type>> (type)); }

    //==============================================================================
    /** Returns true if a Modifier type has been registered for this ValueTree type. */
    bool isModifierType (const juce::Identifier&) const;

    /** Creates a Modifier for a state, or returns nullptr if its type isn't registered
        or the type created a Modifier that doesn't use the state it was given.
        The caller has to call initialise on the Modifier.
    */
    Modifier::Ptr createModifier (Edit&, const juce::ValueTree&) const;

private:
    juce::OwnedArray<BuiltInType> builtInTypes;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModifierManager)
};

} // namespace tracktion::inline engine
