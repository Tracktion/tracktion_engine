/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#pragma once

namespace tracktion::inline engine {

struct PluginScanHelpers
{

static constexpr const char* commandLineUID = "PluginScan";

struct CustomScanner;

//==============================================================================
struct PluginScanMasterProcess  : private juce::ChildProcessCoordinator
{
    PluginScanMasterProcess (Engine& e)
        : timeout (e.getEngineBehaviour().getPluginScanTimeout()), engine (e)
    {}

    bool ensureChildProcessLaunched()
    {
        if (launched)
            return true;

        crashed = false;
        // don't get stdout or strerr from the child process. We don't do anything with it and it fills up the pipe and hangs
        launched = launchWorkerProcess (juce::File::getSpecialLocation (juce::File::currentExecutableFile),
                                        commandLineUID, 0, 0);

        if (launched)
        {
            TRACKTION_LOG ("----- Launched Plugin Scan Process");
        }
        else
        {
            TRACKTION_LOG_ERROR ("Failed to launch child process");
            showVirusCheckerWarning();
        }

        return launched;
    }

    bool sendScanRequest (juce::AudioPluginFormat& format,
                          const juce::String& fileOrIdentifier, int requestID)
    {
        juce::XmlElement m ("SCAN");
        m.setAttribute ("id", requestID);
        m.setAttribute ("type", format.getName());
        m.setAttribute ("file", fileOrIdentifier);

        if (timeout)
            m.setAttribute ("timeoutMs", (int) timeout->count());

        return sendMessageToWorker (createScanMessage (m));
    }

    bool waitForReply (int requestID, const juce::String& fileOrIdentifier,
                       juce::OwnedArray<juce::PluginDescription>& result,
                       CustomScanner& scanner)
    {
      #if ! TRACKTION_LOG_ENABLED
        juce::ignoreUnused (fileOrIdentifier);
      #endif

        // The wall clock moves on while the computer is asleep or if it is changed, which isn't
        // time the plugin has had, so add up the time between polls and limit what one can add
        constexpr double maxMsPerPoll = 200.0;
        auto lastPoll = juce::Time::getMillisecondCounterHiRes();
        double elapsedMs = 0.0;

        for (;;)
        {
            auto reply = findReply (requestID);

            const auto now = juce::Time::getMillisecondCounterHiRes();
            elapsedMs += juce::jlimit (0.0, maxMsPerPoll, now - lastPoll);
            lastPoll = now;
            const auto elapsed = juce::RelativeTime::milliseconds (juce::roundToInt (elapsedMs));

            if (reply == nullptr || ! reply->hasTagName ("FOUND"))
            {
                // Checked before crashes, as the child process terminates itself after the same time
                if (timeout && elapsedMs >= (double) timeout->count())
                {
                    TRACKTION_LOG_ERROR ("Plugin scan timed out after " + elapsed.getDescription() + ":  " + fileOrIdentifier);
                    timedOut = true;
                    return false;
                }

                if (crashed)
                {
                    TRACKTION_LOG_ERROR ("Plugin crashed:  " + fileOrIdentifier);
                    return false;
                }

                if (scanner.shouldAbortScan() || ! launched)
                {
                    TRACKTION_LOG ("Plugin scan cancelled");
                    return false;
                }

                juce::Thread::sleep (10);
                continue;
            }

            if (reply->getNumChildElements() == 0)
                TRACKTION_LOG ("No plugins found in: " + fileOrIdentifier);

            for (auto e : reply->getChildIterator())
            {
                juce::PluginDescription desc;

                if (desc.loadFromXml (*e))
                {
                    auto newDesc = new juce::PluginDescription (desc);
                    newDesc->lastInfoUpdateTime = juce::Time::getCurrentTime();
                    result.add (newDesc);

                    TRACKTION_LOG ("Added " + desc.pluginFormatName + ": " + desc.name + "  [" + elapsed.getDescription() + "]");
                }
                else
                {
                    jassertfalse;
                }
            }

            return true;
        }
    }

    void handleMessage (const juce::XmlElement& xml)
    {
        if (xml.hasTagName ("FOUND"))
        {
            const juce::ScopedLock sl (replyLock);
            replies.add (new juce::XmlElement (xml));
        }
    }

    void handleConnectionLost() override
    {
        crashed = true;
    }

    volatile bool launched = false, crashed = false, timedOut = false;

    /** The longest a single plugin can take to scan, or nullopt for no limit.
        @see EngineBehaviour::getPluginScanTimeout
    */
    std::optional<std::chrono::milliseconds> timeout;

private:
    Engine& engine;
    juce::OwnedArray<juce::XmlElement> replies;
    juce::CriticalSection replyLock;
    bool hasShownVirusCheckerWarning = false;

    void showVirusCheckerWarning()
    {
        if (! hasShownVirusCheckerWarning)
        {
            hasShownVirusCheckerWarning = true;

            engine
                .getUIBehaviour().showWarningAlert ("Plugin Scanning...",
                                                    TRANS("There are some problems in launching a child-process to scan for plugins.")
                                                       + "\n\n"
                                                       + TRANS("If you have a virus-checker or firewall running, you may need to temporarily disable it for the scan to work correctly."));
        }
    }

    std::unique_ptr<juce::XmlElement> findReply (int requestID)
    {
        for (int i = replies.size(); --i >= 0;)
            if (replies.getUnchecked(i)->getIntAttribute ("id") == requestID)
                return std::unique_ptr<juce::XmlElement> (replies.removeAndReturn (i));

        return {};
    }

    void handleMessageFromWorker (const juce::MemoryBlock& mb) override
    {
        if (auto xml = juce::parseXML (mb.toString()))
            handleMessage (*xml);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginScanMasterProcess)
};

//==============================================================================
struct PluginScanChildProcess  : public juce::ChildProcessWorker,
                                 private juce::AsyncUpdater
{
    PluginScanChildProcess()
    {
        juce::addDefaultFormatsToManager (pluginFormatManager);
    }

    void handleConnectionMade() override {}

    void handleConnectionLost() override
    {
        std::exit (0);
    }

    /** Calls a function if it isn't destroyed within a time limit. */
    struct Watchdog  : private juce::Thread
    {
        Watchdog (std::chrono::milliseconds timeoutToUse, std::function<void()> onTimeoutToUse)
            : juce::Thread ("Plugin scan watchdog"),
              timeout (timeoutToUse), onTimeout (std::move (onTimeoutToUse))
        {
            startThread();
        }

        ~Watchdog() override
        {
            finished.signal();
            stopThread (-1);
        }

    private:
        const std::chrono::milliseconds timeout;
        std::function<void()> onTimeout;
        juce::WaitableEvent finished;

        void run() override
        {
            if (! finished.wait ((double) timeout.count()))
                onTimeout();
        }
    };

    void handleScanMessage (int requestID, const juce::String& formatName, const juce::String& fileOrIdentifier,
                            std::optional<std::chrono::milliseconds> timeout = {})
    {
        // A plugin can block this thread indefinitely (e.g. with a modal licence dialog), which also
        // stops the message thread handling the coordinator's kill message, so exit from another thread
        std::unique_ptr<Watchdog> watchdog;

        if (timeout)
            watchdog = std::make_unique<Watchdog> (*timeout, [] { juce::Process::terminate(); });

        juce::XmlElement result ("FOUND");
        result.setAttribute ("id", requestID);

        for (int i = 0; i < pluginFormatManager.getNumFormats(); ++i)
        {
            auto format = pluginFormatManager.getFormat (i);

            if (format->getName() == formatName)
            {
                juce::OwnedArray<juce::PluginDescription> found;
                format->findAllTypesForFile (found, fileOrIdentifier);

                for (auto pd : found)
                    result.addChildElement (pd->createXml().release());

                break;
            }
        }

        sendMessageToCoordinator (createScanMessage (result));
    }

    void handleMessage (const juce::XmlElement& xml)
    {
        if (! xml.hasTagName ("SCAN"))
            return;

        std::optional<std::chrono::milliseconds> timeout;

        if (xml.hasAttribute ("timeoutMs"))
            timeout = std::chrono::milliseconds (xml.getIntAttribute ("timeoutMs"));

        handleScanMessage (xml.getIntAttribute ("id"),
                           xml.getStringAttribute ("type"),
                           xml.getStringAttribute ("file"),
                           timeout);
    }

private:
    juce::AudioPluginFormatManager pluginFormatManager;
    juce::OwnedArray<juce::XmlElement, juce::CriticalSection> pendingMessages;

    void handleMessageFromCoordinator (const juce::MemoryBlock& mb) override
    {
        if (auto xml = juce::parseXML (mb.toString()))
        {
            pendingMessages.add (xml.release());
            triggerAsyncUpdate();
        }
    }

    void handleMessageSafely (const juce::XmlElement& m)
    {
       #if JUCE_WINDOWS
        __try
        {
       #endif

            handleMessage (m);

       #if JUCE_WINDOWS
        }
        __except (1)
        {
            juce::Process::terminate();
        }
       #endif
    }

    void handleAsyncUpdate() override
    {
        while (pendingMessages.size() > 0)
            if (auto xml = pendingMessages.removeAndReturn (0))
                handleMessageSafely (*xml);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginScanChildProcess)
};

//==============================================================================
struct CustomScanner  : public juce::KnownPluginList::CustomScanner
{
    CustomScanner (Engine& e) : engine (e) {}

    bool findPluginTypesFor (juce::AudioPluginFormat& format,
                             juce::OwnedArray<juce::PluginDescription>& result,
                             const juce::String& fileOrIdentifier) override
    {
        const auto succeeded = findTypes (format, result, fileOrIdentifier);
        keepUpdateTimesOfUnchangedPlugins (result);
        return succeeded;
    }

    /** Some formats (e.g. LV2) re-describe every plugin on each scan, which would stamp them
        all as just updated. This keeps the existing update time if the plugin hasn't changed.
    */
    void keepUpdateTimesOfUnchangedPlugins (juce::OwnedArray<juce::PluginDescription>& result)
    {
        for (const auto& existing : engine.getPluginManager().knownPluginList.getTypes())
            for (auto desc : result)
                if (desc != nullptr
                     && desc->isDuplicateOf (existing)
                     && desc->lastFileModTime == existing.lastFileModTime
                     && desc->version == existing.version)
                    desc->lastInfoUpdateTime = existing.lastInfoUpdateTime;
    }

    bool findTypes (juce::AudioPluginFormat& format,
                    juce::OwnedArray<juce::PluginDescription>& result,
                    const juce::String& fileOrIdentifier)
    {
        CRASH_TRACER

        if (engine.getPluginManager().usesSeparateProcessForScanning()
            && shouldUseSeparateProcessToScan (format, fileOrIdentifier))
        {
            if (masterProcess != nullptr && masterProcess->crashed)
                masterProcess = nullptr;

            if (masterProcess == nullptr)
                masterProcess = std::make_unique<PluginScanMasterProcess> (engine);

            if (masterProcess->ensureChildProcessLaunched())
            {
                auto requestID = juce::Random().nextInt();

                if (! shouldAbortScan()
                     && masterProcess->sendScanRequest (format, fileOrIdentifier, requestID)
                     && ! shouldAbortScan())
                {
                    if (masterProcess->waitForReply (requestID, fileOrIdentifier, result, *this))
                        return true;

                    // A plugin that times out would just time out again, so don't retry it.
                    // Start the next plugin in a new process as this one may never respond.
                    if (masterProcess->timedOut)
                    {
                        masterProcess.reset();
                        return false;
                    }

                    // if there's a crash, give it a second chance with a fresh child process,
                    // in case the real culprit was whatever plugin preceded this one.
                    if (masterProcess != nullptr && masterProcess->crashed && ! shouldAbortScan())
                    {
                        masterProcess.reset();
                        masterProcess = std::make_unique<PluginScanMasterProcess> (engine);

                        const bool succeeded = masterProcess->ensureChildProcessLaunched()
                                                 && ! shouldAbortScan()
                                                 && masterProcess->sendScanRequest (format, fileOrIdentifier, requestID)
                                                 && ! shouldAbortScan()
                                                 && masterProcess->waitForReply (requestID, fileOrIdentifier, result, *this);

                        // As above, the next plugin mustn't be sent to a process that has timed out
                        if (masterProcess->timedOut)
                            masterProcess.reset();

                        return succeeded;
                    }
                }

                return false;
            }

            // panic! Can't run the child for some reason, so just do it here..
            TRACKTION_LOG_ERROR ("Falling back to scanning in main process..");
            masterProcess.reset();
        }

        format.findAllTypesForFile (result, fileOrIdentifier);
        return true;
    }

    static bool shouldUseSeparateProcessToScan (juce::AudioPluginFormat& format, const juce::String fileOrIdentifier)
    {
        auto name = format.getName();

        // AUv3s should be scanned in the same process but on a background thread as the child process scans in the main thread
        if (name.containsIgnoreCase ("AudioUnit"))
            return ! requiresUnblockedMessageThread (format, fileOrIdentifier);

        return name.containsIgnoreCase ("VST")
                || name.containsIgnoreCase ("LADSPA");
    }

    static bool requiresUnblockedMessageThread (juce::AudioPluginFormat& format, const juce::String fileOrIdentifier)
    {
        juce::PluginDescription desc;
        desc.fileOrIdentifier = fileOrIdentifier;
        desc.uniqueId = desc.deprecatedUid = 0;

        return format.requiresUnblockedMessageThreadDuringCreation (desc);
    }

    void scanFinished() override
    {
        TRACKTION_LOG ("----- Ended Plugin Scan");
        abortScan = false;
        masterProcess.reset();

        if (auto callback = engine.getPluginManager().scanCompletedCallback)
            callback();
    }

    void cancelScan()
    {
        abortScan = true;
    }

    bool shouldAbortScan() const
    {
        return abortScan || shouldExit();
    }

    Engine& engine;
    std::unique_ptr<PluginScanMasterProcess> masterProcess;
    std::atomic<bool> abortScan { false };
};


static juce::MemoryBlock createScanMessage (const juce::XmlElement& xml)
{
    juce::MemoryOutputStream mo;
    xml.writeTo (mo, juce::XmlElement::TextFormat().withoutHeader().singleLine());
    return mo.getMemoryBlock();
}

};

} // namespace tracktion::inline engine
