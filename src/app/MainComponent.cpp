#include "MainComponent.h"
#include "DawTools.h"
#include "AppInfo.h"
#include "WinElevation.h"
#include "GlobalKeys.h"

namespace ff
{
// ------------------------------------------------------------------ nav

// The section buttons sit in the top bar, left of the transport: three columns, two rows (the hidden section is skipped).
static constexpr float navFontSize = 15.0f;

int SectionNav::preferredWidth() const
{
    auto f = titleFont (navFontSize);
    int w = 0;
    for (int i = 0; i < names.size(); ++i)
        if (i != hidden) w = juce::jmax (w, juce::GlyphArrangement::getStringWidthInt (f, names[i]));
    return 3 * (w + 10) + 4;
}

juce::Rectangle<int> SectionNav::buttonBounds (int index) const
{
    if (index == hidden || index < 0 || index >= names.size()) return {};
    int slot = 0;
    for (int i = 0; i < index; ++i)
        if (i != hidden) ++slot;
    const int cols = 3, rows = 2, gap = 2;
    const int bw = (getWidth() - gap * (cols - 1)) / cols, bh = (getHeight() - gap * (rows - 1)) / rows;
    const int col = slot % cols, row = slot / cols;
    return { col * (bw + gap), row * (bh + gap), bw, bh };
}

int SectionNav::indexAt (juce::Point<int> p) const
{
    for (int i = 0; i < names.size(); ++i)
        if (i != hidden && buttonBounds (i).contains (p)) return i;
    return -1;
}

void SectionNav::paint (juce::Graphics& g)
{
    for (int i = 0; i < names.size(); ++i)
    {
        if (i == hidden) continue;
        auto b = buttonBounds (i);
        const bool sel = i == selected;
        g.setColour (sel ? palette::panelHi : (i == hover ? palette::panelHi.withAlpha (0.6f) : palette::bg.withAlpha (0.5f)));
        g.fillRoundedRectangle (b.toFloat(), 3.0f);
        g.setColour (sel ? palette::accent : palette::outline);
        g.drawRoundedRectangle (b.toFloat().reduced (0.5f), 3.0f, 1.0f);
        g.setColour (sel ? palette::text : palette::textDim);
        g.setFont (titleFont (navFontSize));
        g.drawText (names[i], b, juce::Justification::centred);
    }
}

void SectionNav::mouseDown (const juce::MouseEvent& e)
{
    const int i = indexAt (e.getPosition());
    if (i >= 0 && onSelect)
        onSelect (i);
}

void SectionNav::mouseMove (const juce::MouseEvent& e)
{
    hover = indexAt (e.getPosition());
    setTooltip (hover >= 0 && ! implemented[hover] ? "Planned for a later milestone" : juce::String());
    repaint();
}

// ------------------------------------------------------------------ main

void MainComponent::parentHierarchyChanged()
{
    if (auto* top = getTopLevelComponent(); top != nullptr && top != this) FloatAboveApp::setMainWindow (top);
}

MainComponent::MainComponent (juce::PropertiesFile& s) : settings (s)
{
    setLookAndFeel (&lnf);
    juce::LookAndFeel::setDefaultLookAndFeel (&lnf);

    std::unique_ptr<juce::XmlElement> savedDevice (settings.getXmlValue ("audioDeviceState"));
    host.initialise (savedDevice.get());

    pluginManager = std::make_unique<PluginManager> (settings);
    pluginManager->getUndoManager = [this]() -> juce::UndoManager* { return doc != nullptr ? &doc->undo() : nullptr; };
    doc = std::make_unique<ProjectDocument> (host, settings);
    session = std::make_unique<SessionController> (host, *doc, settings);
    transport = std::make_unique<TransportBar> (host, *doc, &settings);
    studioPage = std::make_unique<StudioPage> (*doc, host, *session, settings);
    tunerPanel = std::make_unique<TunerPanel> (host, settings);
    metronomePanel = std::make_unique<MetronomePanel> (host, *doc, settings);
    mixerPage = std::make_unique<MixerPage> (host, *doc, *session, settings);
    settingsPage = std::make_unique<SettingsPage> (host, *doc, settings);

    tabPage = std::make_unique<TabPage> (*doc, host, settings);
    drumPage = std::make_unique<MidiStudioPage> (*doc, host, *session, settings);
    trainingPage = std::make_unique<TrainingPage> (host, *doc, settings);
    effectsPage = std::make_unique<RigEditor> (*doc, host, *session, settings);
    t3kClient = std::make_unique<t3k::Client> (settings);
    fx::builtin::setBrandLogo (logoImage());
    fx::builtin::tone3000Browser() = [this] (bool cab, std::function<void (const juce::File&, bool)> load) { openTone3000 (cab, "the NAM Amp plugin", std::move (load)); };
    effectsPage->setTone3000Handler ([this, ed = juce::Component::SafePointer<RigEditor> (effectsPage.get())] (bool cab) {
        if (ed != nullptr) openTone3000 (*ed, cab);
    });

    const juce::StringArray names { "Editor", "Mixer", "MIDI Studio", "Guitar Tabs", "Training", "Effects & Amps", "Settings" };
    pages = { studioPage.get(), mixerPage.get(), drumPage.get(), tabPage.get(), trainingPage.get(), effectsPage.get(), settingsPage.get() };
    nav.names = names;
    nav.implemented = { true, true, true, true, true, true, true };
    nav.hidden = settingsSection;
    transport->onSettings = [this] { showSection (settingsSection); };
    transport->onPlayStop = [this] { togglePlayForSection(); };
    transport->onReturnToStart = [this] { returnToStartForSection(); };
    nav.onSelect = [this] (int i) { showSection (i); };
    addAndMakeVisible (nav);
    for (auto* p : pages)
        addChildComponent (p);

    addAndMakeVisible (*transport);
    for (auto* l : { &statusLeft, &statusRight })
    {
        styleLabel (*l, 12.0f);
        addAndMakeVisible (l);
    }
    statusRight.setJustificationType (juce::Justification::centredRight);
    addChildComponent (loadingOverlay);
    loadingOverlay.source = [this] {
        auto l = session != nullptr ? session->rigs().loadingNames() : juce::StringArray();
        if (session != nullptr) l.addArray (session->cache.loadingFiles());
        return l;
    };

    doc->onStateChanged = [this] { updateTitleAndStatus(); };
    doc->onTreeReplaced = [this] {
        if (doc->tracks().getNumChildren() > 0) loadingOverlay.begin ("Loading " + doc->displayName() + "...");   // shown and painted before the heavy part
        rigWindows.clear();
        session->rebind();
        transport->rebind();
        studioPage->rebind();
        mixerPage->rebind();
        tabPage->rebind();
        drumPage->rebind();
        effectsPage->rebind();
        metronomePanel->rebind();
        if (const auto pg = doc->tree().getProperty (timeline::ids::uiPage); pg.isInt() && (int) pg >= 0 && (int) pg < pages.size()) showSection ((int) pg);
    };
    transport->onRecord = [this] { session->toggleRecord(); };
    transport->onOpenTuner = [this] { openTuner(); };
    transport->cpuRows = [this] { return session->rigs().cpuBreakdown(); };
    session->onOpenRig = [this] (juce::ValueTree t) { openRigWindow (t); };
    session->rigs().onPluginRemoved = [this] (juce::AudioPluginInstance* p) { if (pluginManager != nullptr) pluginManager->closeEditor (p); };
    settingsPage->setPluginPanel (pluginManager->createManagerPanel());
    pluginManager->onShowManager = [this] { showSection (settingsSection); settingsPage->showTab (1); };
    studioPage->arrange.onQuantizeRequested = [this] (bool fromMenu) { openQuantize (fromMenu); };
    studioPage->arrange.onExportRequested = [this] { ExportDialog::show (this, *doc, *session, host, settings); };
    effectsPage->setPluginManager (pluginManager.get());
    session->plugins = pluginManager.get();
    pluginManager->onLoadingPlugin = [this] (const juce::String& name) {
        loadingOverlay.setCurrent ("loading " + name);
        loadingOverlay.refreshNow();   // paint before the plugin blocks the window
    };
    pluginManager->onPluginsReenabled = [this] { if (session != nullptr) session->rigs().retryFailedPlugins(); };
    juce::Timer::callAfterDelay (800, [safe = juce::Component::SafePointer<MainComponent> (this)] {
        if (safe != nullptr && safe->pluginManager != nullptr) safe->pluginManager->reportPreviousCrash (safe.getComponent());
    });
    transport->onOpenMetronome = [this] { openMetronome(); };
    session->onError = [this] (const juce::String& t, const juce::String& m) { showError (t, m); };
    host.onDeviceChanged = [this] {
        tunerPanel->refreshInputs();
        session->deviceChanged();
        studioPage->arrange.deviceChanged();
        effectsPage->setActive (currentSection == effectsSection);
        if (auto xml = host.createStateXml())
            settings.setValue ("audioDeviceState", xml.get());
        updateTitleAndStatus();
    };

    commandManager.registerAllCommandsForTarget (this);
    commandManager.registerAllCommandsForTarget (juce::JUCEApplication::getInstance());
    if (auto km = settings.getXmlValue ("keyMappings"))
        commandManager.getKeyMappings()->restoreFromXml (*km);
    addKeyListener (commandManager.getKeyMappings());
    setWantsKeyboardFocus (true);
    // (straight to perform(): from another window the command manager would look for a target in that window)
    globalkeys::setHandler ([this] (const juce::KeyPress& k) {
        if (k.getKeyCode() == juce::KeyPress::spaceKey) return perform (juce::ApplicationCommandTarget::InvocationInfo (cmdPlayStop));
        const auto c = juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) k.getKeyCode());
        const bool redo = c == 'Y' || k.getModifiers().isShiftDown();
        return perform (juce::ApplicationCommandTarget::InvocationInfo (redo ? cmdRedo : cmdUndo));
    });
    globalkeys::install (*this);

#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (this);
#else
    menuBar = std::make_unique<juce::MenuBarComponent> (this);
    addAndMakeVisible (*menuBar);
#endif
    setApplicationCommandManagerToWatch (&commandManager);

    showSection (juce::jlimit (0, pages.size() - 1, settings.getIntValue ("lastSection", 0)));  // an old "Tools" index lands on Settings
    updateTitleAndStatus();
    setSize (1440, 900);
    startTimerHz (4);

    // the AI assistant (MCP) server: only when the person switched it on
    mcp = std::make_unique<McpServer> ("ravenyr", FF_VERSION_STRING,
        "RAVENYR STUDIO is a DAW. Use list_tracks / analyze_tracks to look before you change anything, change little at a time, and tell the user what you did "
        "(every change can be taken back with undo). You cannot hear: say so when a decision needs ears, and rely on the measurements.");
    registerDawTools (*mcp, *doc, *session);
    auto applyMcp = [this] (bool on) -> juce::String {
        if (! on) { mcp->stop(); return "Off."; }
        const int port = settings.getIntValue ("mcpPort", 7117);
        if (! mcp->start (port)) return "Could not start: port " + juce::String (port) + " is in use.";
        return "On: http://127.0.0.1:" + juce::String (port) + "/mcp (this computer only). In Claude Code: claude mcp add --transport http ravenyr http://127.0.0.1:" + juce::String (port) + "/mcp";
    };
    settingsPage->onMcpToggled = applyMcp;
    if (settings.getBoolValue ("mcpEnabled", false)) settingsPage->setMcpStatus (applyMcp (true));
}

MainComponent::~MainComponent()
{
    stopTimer();
    mcp.reset();   // before the project it works on
    globalkeys::uninstall();
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (nullptr);
#endif
    if (auto km = commandManager.getKeyMappings()->createXml (true))
        settings.setValue ("keyMappings", km.get());
    if (auto xml = host.createStateXml())
        settings.setValue ("audioDeviceState", xml.get());
    settings.setValue ("lastSection", currentSection);
    settings.saveIfNeeded();

    host.engine.stop();
    tabPage->setActive (false);
    drumPage->setActive (false);
    trainingPage->setActive (false);
    transport.reset();
    pages.clear();
    tabPage.reset();
    drumPage.reset();
    effectsPage.reset();
    t3kClient.reset();
    milestonePages.clear();
    projectWindow.reset();
    quantizeWindow.reset();
    quantizeDialog.reset();
    studioPage.reset();
    rigWindows.clear();
    t3kWindow.reset();
    t3kPanel.reset();
    tunerWindow.reset();
    metronomeWindow.reset();
    tunerPanel.reset();
    metronomePanel.reset();
    mixerPage.reset();
    settingsPage.reset();
    pluginManager->closeAllEditors();
    host.deviceManager.closeAudioDevice();
    host.engine.dropGraphWhileStopped();   // plugins held by track rigs go before their formats
    session.reset();
    doc.reset();
    pluginManager.reset();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void MainComponent::showSection (int index)
{
    // the tab and drum sections drive the engine in score mode; switch the old one off first
    if (tabPage != nullptr && index != tabsSection) tabPage->setActive (false);
    if (drumPage != nullptr && index != drumSection)
    {
        // MIDI Studio keeps playing when you look at the editor or the mixer; any other section ends it
        const bool keep = index == 0 || index == 1;
        drumPage->setActive (false, keep);
        if (! keep) drumPage->endBackground();
    }
    if (tabPage != nullptr && index == tabsSection) tabPage->setActive (true);
    if (drumPage != nullptr && index == drumSection) drumPage->setActive (true);
    if (trainingPage != nullptr) trainingPage->setActive (index == trainingSection);
    if (effectsPage != nullptr) effectsPage->setActive (index == effectsSection);
    currentSection = index;
    if (doc != nullptr) doc->setUiProperty (doc->tree(), timeline::ids::uiPage, index);   // reopens on this page
    nav.selected = index;
    nav.repaint();   // the highlighted button follows at once (it used to wait for the next mouse move)
    layoutPages();
    transport->setSettingsActive (index == settingsSection);
    for (int i = 0; i < pages.size(); ++i)
        pages[i]->setVisible (i == index);
    commandManager.commandStatusChanged();
}

void MainComponent::updateTitleAndStatus()
{
    if (onTitleChanged)
        onTitleChanged (juce::String (FF_DISPLAY_NAME) + " - " + doc->displayName());

    juce::String left = doc->displayName() + "   ";
    left << (doc->hasLocation() ? doc->getBundle().getFullPathName() : juce::String ("(not saved)"));
    if (doc->lastAutosave() != juce::Time())
        left << dotSep() << "autosaved " << doc->lastAutosave().formatted ("%H:%M:%S");
    // what the session is still loading (plugins, instruments, amp models, audio files)
    auto loading = session != nullptr ? session->rigs().loadingNames() : juce::StringArray();
    if (session != nullptr) loading.addArray (session->cache.loadingFiles());
    if (loading.isEmpty())
    {
        statusLeft.setColour (juce::Label::textColourId, palette::textDim);
        statusLeft.setTooltip ({});
        statusLeft.setText (left, juce::dontSendNotification);
    }
    else
    {
        juce::String text = "Loading: ";
        for (int i = 0; i < juce::jmin (4, loading.size()); ++i) text << (i > 0 ? ", " : "") << loading[i];
        if (loading.size() > 4) text << " and " << (loading.size() - 4) << " more";
        statusLeft.setColour (juce::Label::textColourId, palette::accent);
        statusLeft.setText (text + "...", juce::dontSendNotification);
        statusLeft.setTooltip (loading.joinIntoString ("\n"));
    }

    statusRight.setText (host.lastError.isNotEmpty() ? host.lastError : host.deviceSummary(), juce::dontSendNotification);
    statusRight.setColour (juce::Label::textColourId, host.hasDevice() ? palette::textDim : palette::warn);
    if (studioPage) studioPage->refreshInfo();
    commandManager.commandStatusChanged();
}

void MainComponent::timerCallback()
{
    updateTitleAndStatus();
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (palette::bg);
    if (! navBand.isEmpty())   // the same panel as the transport bar, so there is no dark patch behind the page buttons
    {
        g.setColour (palette::panel);
        g.fillRect (navBand);
        g.setColour (palette::outline);
        g.drawHorizontalLine (navBand.getBottom() - 1, (float) navBand.getX(), (float) navBand.getRight());
    }
    if (! logoArea.isEmpty())
    {
        g.setColour (palette::panel);
        g.fillRect (logoArea);
        g.setColour (palette::outline);
        g.drawVerticalLine (logoArea.getRight() - 1, (float) logoArea.getY(), (float) logoArea.getBottom());
        g.drawHorizontalLine (logoArea.getBottom() - 1, (float) logoArea.getX(), (float) logoArea.getRight());
        if (auto img = logoImage(); img.isValid())
        {
            // a big image drawn small aliases: halve it with smoothing until it is close to the size on screen, then draw
            const auto dest = logoArea.reduced (8, 3).toFloat();
            const auto fit = juce::RectanglePlacement (juce::RectanglePlacement::centred).appliedTo (img.getBounds().toFloat(), dest);
            const float scale = juce::jmax (1.0f, (float) g.getInternalContext().getPhysicalPixelScaleFactor());
            const int tw = juce::roundToInt (fit.getWidth() * scale), th = juce::roundToInt (fit.getHeight() * scale);
            static juce::Image cached;
            if (cached.getWidth() != tw || cached.getHeight() != th)
            {
                auto work = img;
                while (work.getWidth() > tw * 2)
                    work = work.rescaled (work.getWidth() / 2, work.getHeight() / 2, juce::Graphics::highResamplingQuality);
                cached = work.rescaled (tw, th, juce::Graphics::highResamplingQuality);
            }
            g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
            g.drawImage (cached, fit);
        }
    }
    auto status = getLocalBounds().removeFromBottom (26);
    g.setColour (palette::panel);
    g.fillRect (status);
    g.setColour (palette::outline);
    g.drawHorizontalLine (status.getY(), 0.0f, (float) getWidth());
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    if (menuBar)
        menuBar->setBounds (r.removeFromTop (24));
    auto top = r.removeFromTop (64);
    logoArea = top.removeFromLeft (200);   // the logo, right under the menus
    const int navW = nav.preferredWidth();
    navBand = top.removeFromLeft (navW + 16);   // the section buttons: 3 columns x 2 rows, left of the transport
    transport->setBounds (top);
    // centred between the logo and the first transport button
    const int firstX = transport->getX() + transport->firstControlX();
    const int space = firstX - navBand.getX();
    nav.setBounds (juce::jmax (navBand.getX() + 4, navBand.getX() + (space - navW) / 2), navBand.getY() + 5, navW, navBand.getHeight() - 10);
    navBand = navBand.withRight (transport->getX());
    nav.toFront (false);   // centred in a wide window the buttons can lie over the transport bar: they must stay on top
    auto status = r.removeFromBottom (26).reduced (10, 0);
    statusRight.setBounds (status.removeFromRight (status.getWidth() / 2));
    statusLeft.setBounds (status);

    pagesArea = r;
    layoutPages();
    loadingOverlay.setBounds (getLocalBounds());
}

void MainComponent::togglePlayForSection()
{
    if (currentSection == tabsSection) tabPage->togglePlay();
    else if (currentSection == drumSection) drumPage->togglePlay();
    else if (currentSection == trainingSection) trainingPage->togglePlay();
    else if (! drumPage->endBackground()) host.engine.togglePlay();   // play/stop ends MIDI Studio audio left playing in the background
}

void MainComponent::returnToStartForSection()
{
    if (currentSection == drumSection) drumPage->goToStart();
    else { drumPage->endBackground(); host.engine.returnToZero(); }
}

void MainComponent::layoutPages()
{
    for (auto* p : pages)
        p->setBounds (pagesArea);
}

// ------------------------------------------------------------------ file flows

void MainComponent::showError (const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle (title)
                                      .withMessage (message)
                                      .withButton ("OK")
                                      .withAssociatedComponent (this),
                                  nullptr);
}

void MainComponent::withChangesHandled (std::function<void()> continuation)
{
    if (! doc->isDirty())
    {
        continuation();
        return;
    }
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle ("Unsaved changes")
                                      .withMessage ("Save changes to \"" + doc->tree()[project::ids::name].toString() + "\" first?")
                                      .withButton ("Save")
                                      .withButton ("Don't Save")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (this),
                                  [safe, continuation] (int result) {
                                      if (safe == nullptr) return;
                                      if (result == 1) safe->saveThen (continuation);
                                      else if (result == 2) continuation();
                                  });
}

void MainComponent::saveThen (std::function<void()> continuation)
{
    if (! doc->hasLocation())
    {
        saveAsThen (continuation);
        return;
    }
    session->rigs().captureAllPluginStates();
    const auto r = doc->save();
    if (r.failed())
        showError ("Could not save project", r.getErrorMessage());
    else if (continuation)
        continuation();
}

void MainComponent::saveAsThen (std::function<void()> continuation)
{
    auto start = doc->hasLocation() ? doc->getBundle().getParentDirectory()
                                    : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Save project as", start.getChildFile (doc->tree()[project::ids::name].toString()), "*");
    juce::Component::SafePointer<MainComponent> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe, continuation] (const juce::FileChooser& fc) {
                              if (safe == nullptr) return;
                              const auto picked = fc.getResult();
                              if (picked == juce::File()) return;
                              const auto bundle = project::Bundle::normaliseBundlePath (picked);
                              auto doSave = [safe, bundle, continuation] {
                                  if (safe == nullptr) return;
                                  safe->session->rigs().captureAllPluginStates();
                                  const auto r = safe->doc->saveTo (bundle);
                                  if (r.failed())
                                      safe->showError ("Could not save project", r.getErrorMessage());
                                  else if (continuation)
                                      continuation();
                              };
                              if (bundle != safe->doc->getBundle() && bundle.exists() && project::Bundle::isBundle (bundle))
                              {
                                  juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                                                    .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                                    .withTitle ("Overwrite project?")
                                                                    .withMessage ("\"" + bundle.getFileName() + "\" already exists. Overwrite it with this project?\n\n"
                                                                                  "The old project is moved to the Recycle Bin / Trash.")
                                                                    .withButton ("Overwrite")
                                                                    .withButton ("Cancel")
                                                                    .withAssociatedComponent (safe),
                                                                [safe, bundle, doSave] (int r) {
                                                                    if (r != 1 || safe == nullptr) return;
                                                                    if (! bundle.moveToTrash() && ! bundle.deleteRecursively())
                                                                    {
                                                                        safe->showError ("Could not overwrite", "Could not remove the existing " + bundle.getFullPathName()
                                                                                                                  + ". Is it open in another program?");
                                                                        return;
                                                                    }
                                                                    doSave();
                                                                });
                                  return;
                              }
                              doSave();
                          });
}

void MainComponent::openProjectDialog()
{
    chooser = std::make_unique<juce::FileChooser> ("Open project (choose the .ravenyr folder or its .rvn file)",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.rvn;*.ravenyr;*.ffp;*.ffproj");
    juce::Component::SafePointer<MainComponent> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectDirectories,
                          [safe] (const juce::FileChooser& fc) {
                              if (safe != nullptr && fc.getResult() != juce::File())
                                  safe->openProject (fc.getResult());
                          });
}

void MainComponent::openProject (const juce::File& f)
{
    const auto bundle = f.existsAsFile() ? f.getParentDirectory() : f;
    if (! project::Bundle::isBundle (bundle))
    {
        showError ("Not a project", f.getFullPathName() + " is not a RAVENYR project folder.");
        return;
    }
    host.engine.stop();
    loadingOverlay.begin ("Opening " + bundle.getFileNameWithoutExtension() + "...");   // up and painted before any of the work
    const auto r = doc->openBundle (bundle);
    if (r.failed())
        showError ("Problem opening project", r.getErrorMessage());
    showSection (0);
}

void MainComponent::openFromCommandLine (const juce::File& f)
{
    withChangesHandled ([this, f] { openProject (f); });
}

void MainComponent::requestQuit (std::function<void()> quit)
{
    withChangesHandled ([this, quit] {
        doc->endSession();
        quit();
    });
}

bool MainComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3;mid;midi"))
            return true;
    return false;
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    showSection (0);
    studioPage->arrange.importDropped (files, (int) studioPage->arrange.geo.xFor (studioPage->arrange.playhead()), -1);   // new tracks at the playhead
}


void MainComponent::runStartupChecks()
{
    if (isRunningElevated())
    {
        juce::Logger::writeToLog ("Running as administrator: Windows blocks dragging files in from Explorer");
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                          .withTitle ("Running as administrator")
                                          .withMessage ("RAVENYR was started as administrator. Windows does not allow dragging files from Explorer into a program running as administrator.\n\n"
                                                        "Close it and start it normally (not \"Run as administrator\", and not from an installer that is still open) to drag files in.")
                                          .withButton ("OK")
                                          .withAssociatedComponent (this),
                                      nullptr);
    }

    juce::Component::SafePointer<MainComponent> safe (this);
    if (auto rec = doc->findCrashRecovery())
    {
        const auto where = rec->untitled ? juce::String ("an unsaved project") : rec->bundle.getFileNameWithoutExtension();
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                          .withTitle ("Recover unsaved work?")
                                          .withMessage ("RAVENYR did not shut down cleanly. An autosave of " + where
                                                        + " is newer than the last save. Recover it?")
                                          .withButton ("Recover")
                                          .withButton ("Discard")
                                          .withAssociatedComponent (this),
                                      [safe, r = *rec] (int result) {
                                          if (safe == nullptr) return;
                                          if (result == 1)
                                          {
                                              const auto res = safe->doc->recoverFrom (r);
                                              if (res.failed()) safe->showError ("Recovery failed", res.getErrorMessage());
                                          }
                                          else
                                          {
                                              project::Bundle::discardAutosave (r.bundle);
                                              if (r.untitled)
                                                  r.bundle.getChildFile ("Audio").deleteRecursively();
                                          }
                                          safe->doc->beginSession();
                                      });
    }
    else
    {
        doc->beginSession();
    }

    if (! settings.getBoolValue ("firstRunDone", false))
    {
        settings.setValue ("firstRunDone", true);
        settingsPage->setWelcomeVisible (true);
        showSection (settingsSection);
    }
    else if (! host.hasDevice())
    {
        showSection (settingsSection);
    }
}

void MainComponent::openRigWindow (juce::ValueTree track)
{
    const auto id = track[timeline::ids::id].toString();
    if (id.isEmpty()) return;
    auto& w = rigWindows[id];
    if (w.window == nullptr)
    {
        w.editor = std::make_unique<RigEditor> (*doc, host, *session, settings, id);
        w.editor->setActive (true);
        w.editor->setPluginManager (pluginManager.get());
        w.editor->setTone3000Handler ([this, ed = juce::Component::SafePointer<RigEditor> (w.editor.get())] (bool cab) {
            if (ed != nullptr) openTone3000 (*ed, cab);
        });
        w.window = std::make_unique<ToolWindow> (w.editor->windowTitle(), *w.editor, 1180, 760, settings, "rigWindow");
        juce::Component::SafePointer<MainComponent> safe (this);
        w.editor->onTrackGone = [safe, id] { if (safe != nullptr) safe->rigWindows.erase (id); };
    }
    w.window->setName (w.editor->windowTitle());
    w.window->showFront();
}

void MainComponent::openTone3000 (RigEditor& editor, bool cab)
{
    juce::Component::SafePointer<RigEditor> ed (&editor);
    const auto name = editor.windowTitle().fromFirstOccurrenceOf ("NAM amp - ", false, false);
    openTone3000 (cab, name.isEmpty() ? juce::String ("the live rig") : name, [ed] (const juce::File& f, bool isIr) {
        if (ed != nullptr) ed->loadDownloaded (f, isIr);
    });
}

void MainComponent::openTone3000 (bool cab, const juce::String& targetName, std::function<void (const juce::File&, bool isIr)> load)
{
    if (t3kPanel == nullptr)
    {
        t3kPanel = std::make_unique<Tone3000Panel> (*t3kClient);
        t3kWindow = std::make_unique<ToolWindow> ("TONE3000", *t3kPanel, 1100, 680, settings, "tone3000Window");
    }
    t3kPanel->setMode (cab, targetName, std::move (load));
    t3kWindow->showFront();
}

void MainComponent::openTuner()
{
    if (tunerWindow == nullptr)
        tunerWindow = std::make_unique<ToolWindow> ("Tuner", *tunerPanel, 620, 480, settings, "tunerWindow");
    tunerPanel->refreshInputs();
    tunerWindow->showFront();
}

void MainComponent::openQuantize (bool fromMenu)
{
    if (quantizeDialog == nullptr) quantizeDialog = std::make_unique<QuantizeDialog> (*doc, *mcp, settings);
    if (quantizeWindow == nullptr)
        quantizeWindow = std::make_unique<ToolWindow> ("Quantize drums", *quantizeDialog, 640, 640, settings, "quantizeWindow");
    double a = 0, b = 0;
    juce::Array<juce::ValueTree> clipTracks;
    const bool hasSelection = fromMenu && studioPage->arrange.selectedAudioSpan (a, b, clipTracks);
    quantizeDialog->setScope (fromMenu, hasSelection, a, b, hasSelection ? clipTracks : session->selectedTracks);
    quantizeWindow->showFront();
}

void MainComponent::openProjectSheet()
{
    if (projectWindow == nullptr)
        projectWindow = std::make_unique<ToolWindow> ("Project", studioPage->sheet, 760, 440, settings, "projectWindow");
    studioPage->refreshInfo();
    projectWindow->showFront();
}

void MainComponent::openMetronome()
{
    if (metronomeWindow == nullptr)
        metronomeWindow = std::make_unique<ToolWindow> ("Metronome", *metronomePanel, 900, 620, settings, "metronomeWindow");
    metronomeWindow->showFront();
}

void MainComponent::showShortcutEditor()
{
    auto* editor = new juce::KeyMappingEditorComponent (*commandManager.getKeyMappings(), true);
    editor->setSize (560, 520);
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (editor);
    o.dialogTitle = "Keyboard shortcuts";
    o.dialogBackgroundColour = palette::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

// ------------------------------------------------------------------ commands

void MainComponent::getAllCommands (juce::Array<juce::CommandID>& c)
{
    c.addArray ({ cmdNew, cmdOpen, cmdSave, cmdSaveAs, cmdReveal, cmdProject, cmdUndo, cmdRedo, cmdPlayStop, cmdReturnToZero, cmdBackToPlayStart,
                  cmdToggleClick, cmdTapTempo, cmdPracticeMetronome, cmdShortcuts, cmdAbout, cmdTunerWindow, cmdMetronomeWindow, cmdPlugins,
                  cmdRecord, cmdLoop, cmdPunch, cmdAddTrack, cmdImport, cmdImportRaw, cmdExport, cmdSplit, cmdDuplicate, cmdCombineMidi, cmdDelete,
                  cmdCopy, cmdCut, cmdPaste, cmdSelectAll, cmdAddMarker, cmdZoomIn, cmdZoomOut, cmdZoomFit });
    for (int i = 0; i < numSections; ++i)
        c.add (cmdSectionBase + i);
}

void MainComponent::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    using KP = juce::KeyPress;
    const auto cmd = juce::ModifierKeys::commandModifier;
    const auto shift = juce::ModifierKeys::shiftModifier;
    switch (id)
    {
        case cmdNew:   info.setInfo ("New Project", "Start a new untitled project", "File", 0); info.addDefaultKeypress ('n', cmd); break;
        case cmdOpen:  info.setInfo ("Open Project...", "Open a .ravenyr project", "File", 0); info.addDefaultKeypress ('o', cmd); break;
        case cmdSave:  info.setInfo ("Save", "Save the project", "File", 0); info.addDefaultKeypress ('s', cmd); break;
        case cmdSaveAs: info.setInfo ("Save As...", "Save the project to a new location", "File", 0); info.addDefaultKeypress ('s', cmd | shift); break;
        case cmdProject: info.setInfo ("Project Info...", "The project's name, key, notes and file info", "File", 0); break;
        case cmdReveal: info.setInfo ("Show Project Folder", "Reveal the project bundle", "File", 0); info.setActive (doc->hasLocation()); break;
        case cmdUndo:
            info.setInfo ("Undo " + doc->undo().getUndoDescription(), "Undo", "Edit", 0);
            info.setActive (doc->undo().canUndo());
            info.addDefaultKeypress ('z', cmd);
            break;
        case cmdRedo:
            info.setInfo ("Redo " + doc->undo().getRedoDescription(), "Redo", "Edit", 0);
            info.setActive (doc->undo().canRedo());
            info.addDefaultKeypress ('z', cmd | shift);
            info.addDefaultKeypress ('y', cmd);
            break;
        case cmdPlayStop: info.setInfo ("Play / Stop", "Start or stop the transport", "Transport", 0); info.addDefaultKeypress (KP::spaceKey, 0); break;
        case cmdReturnToZero: info.setInfo ("Return to Start", "Move the playhead to bar 1", "Transport", 0); info.addDefaultKeypress (KP::homeKey, 0); info.addDefaultKeypress (KP::returnKey, 0); break;
        case cmdBackToPlayStart: info.setInfo ("Back to Where You Were", "Numpad 0: back to where playback last started; twice quickly: back to the very beginning", "Transport", 0); info.addDefaultKeypress (KP::numberPad0, 0); break;
        case cmdToggleClick: info.setInfo ("Metronome Click", "Click while playing", "Transport", 0); info.setTicked ((bool) doc->metronome()[project::ids::enabled]); info.addDefaultKeypress ('c', 0); break;
        case cmdTapTempo: info.setInfo ("Tap Tempo", "Tap to set the tempo", "Transport", 0); info.addDefaultKeypress ('t', 0); break;
        case cmdPlugins: info.setInfo ("Plugins...", "Scan for and manage VST3 / Audio Unit plugins", "Track", 0); break;
        case cmdTunerWindow: info.setInfo ("Tuner...", "Open the tuner window", "Transport", 0); info.addDefaultKeypress ('u', cmd | shift); break;
        case cmdMetronomeWindow: info.setInfo ("Metronome...", "Open the metronome window (practice metronome, tempo trainer)", "Transport", 0); info.addDefaultKeypress ('m', cmd | shift); break;
        case cmdPracticeMetronome: info.setInfo ("Practice Metronome", "Start/stop the free-running metronome", "Transport", 0); info.setTicked (host.engine.practiceMetronome.load()); info.addDefaultKeypress ('m', 0); break;
        case cmdShortcuts: info.setInfo ("Keyboard Shortcuts...", "View and customise shortcuts", "Help", 0); info.addDefaultKeypress ('/', cmd); break;
        case cmdAbout: info.setInfo ("About " FF_DISPLAY_NAME, "Version information", "Help", 0); break;
        case cmdRecord: info.setInfo ("Record", "Record on armed tracks / punch out", "Transport", 0); info.setTicked (host.engine.isRecordRequested()); info.addDefaultKeypress ('r', 0); info.addDefaultKeypress (KP::numberPadMultiply, 0); info.addDefaultKeypress ('*', 0); break;   // ('*': Windows reports the numpad * as the character)
        case cmdLoop: info.setInfo ("Loop", "Toggle the loop range", "Transport", 0); info.setTicked ((bool) doc->transport()[project::ids::loopEnabled]); info.addDefaultKeypress ('l', 0); break;
        case cmdPunch: info.setInfo ("Punch In/Out", "Record only inside the loop range", "Transport", 0); info.setTicked ((bool) doc->transport()[project::ids::punchEnabled]); info.addDefaultKeypress ('p', 0); break;
        case cmdAddTrack: info.setInfo ("Add Track", "Add an audio track", "Track", 0); info.addDefaultKeypress ('t', cmd); break;
        case cmdImportRaw: info.setInfo ("Import Raw Audio Data...", "Open a headerless audio file (.sac, .raw, .pcm ...): choose its encoding, byte order, channels and sample rate", "Track", 0); break;
        case cmdImport: info.setInfo ("Import Audio / MIDI...", "Import audio files at the playhead, or a MIDI file as instrument tracks", "Track", 0); info.addDefaultKeypress ('i', cmd); break;
        case cmdExport: info.setInfo ("Export Audio...", "Export the mix or stems", "File", 0); info.addDefaultKeypress ('e', cmd); break;
        case cmdSplit: info.setInfo ("Split at Playhead", "Split clips at the playhead", "Edit", 0); info.setActive (currentSection == 0); info.addDefaultKeypress ('s', 0); break;
        case cmdCombineMidi: info.setInfo ("Combine MIDI Clips", "Merge the selected MIDI clips of a track into one clip", "Edit", 0); info.setActive (currentSection == 0 && studioPage->arrange.canCombineMidi()); info.addDefaultKeypress ('j', cmd); break;
        case cmdDuplicate: info.setInfo ("Duplicate", "Duplicate selected clips", "Edit", 0); info.setActive (currentSection == 0 && studioPage->arrange.hasSelection()); info.addDefaultKeypress ('d', cmd); break;
        case cmdDelete: info.setInfo ("Delete", "Delete selected clips", "Edit", 0); info.setActive (currentSection == 0 && (studioPage->arrange.hasSelection() || ! session->selectedTracks.isEmpty())); info.addDefaultKeypress (KP::deleteKey, 0); info.addDefaultKeypress (KP::backspaceKey, 0); break;
        case cmdCopy: info.setInfo ("Copy", "Copy selected clips", "Edit", 0); info.setActive (currentSection == 0 && studioPage->arrange.hasSelection()); info.addDefaultKeypress ('c', cmd); break;
        case cmdCut: info.setInfo ("Cut", "Cut selected clips", "Edit", 0); info.setActive (currentSection == 0 && studioPage->arrange.hasSelection()); info.addDefaultKeypress ('x', cmd); break;
        case cmdPaste: info.setInfo ("Paste", "Paste clips at the playhead", "Edit", 0); info.setActive (currentSection == 0); info.addDefaultKeypress ('v', cmd); break;
        case cmdSelectAll: info.setInfo ("Select All Clips", "Select every clip", "Edit", 0); info.setActive (currentSection == 0); info.addDefaultKeypress ('a', cmd); break;
        case cmdAddMarker: info.setInfo ("Add Marker", "Add a marker at the playhead", "Edit", 0); info.addDefaultKeypress (KP::insertKey, 0); info.addDefaultKeypress ('k', 0); break;
        case cmdZoomIn: info.setInfo ("Zoom In", "Zoom the timeline in", "View", 0); info.addDefaultKeypress ('=', 0); info.addDefaultKeypress ('+', 0); break;
        case cmdZoomOut: info.setInfo ("Zoom Out", "Zoom the timeline out", "View", 0); info.addDefaultKeypress ('-', 0); break;
        case cmdZoomFit: info.setInfo ("Zoom to Fit", "Show the whole song", "View", 0); info.addDefaultKeypress ('f', 0); break;
        default:
            if (id >= cmdSectionBase && id < cmdSectionBase + numSections)
            {
                const int i = id - cmdSectionBase;
                info.setInfo (nav.names[i], "Show " + nav.names[i], "View", 0);
                info.setTicked (currentSection == i);
                info.addDefaultKeypress ('1' + i, cmd);
            }
            break;
    }
}

bool MainComponent::perform (const InvocationInfo& info)
{
    switch (info.commandID)
    {
        case cmdNew:  withChangesHandled ([this] {
            host.engine.stop();
            loadingOverlay.begin ("Starting a new project...");   // up and painted before the old project's plugins are shut down
            doc->newUntitled();
            showSection (0);
        });
        return true;
        case cmdOpen: withChangesHandled ([this] { openProjectDialog(); }); return true;
        case cmdSave: saveThen (nullptr); return true;
        case cmdSaveAs: saveAsThen (nullptr); return true;
        case cmdReveal: if (doc->hasLocation()) doc->getBundle().revealToUser(); return true;
        case cmdProject: openProjectSheet(); return true;
        case cmdUndo: pluginManager->commitPendingChanges(); doc->undo().undo(); return true;
        case cmdRedo: pluginManager->commitPendingChanges(); doc->undo().redo(); return true;
        case cmdPlayStop: togglePlayForSection(); return true;
        case cmdReturnToZero: returnToStartForSection(); return true;
        case cmdBackToPlayStart:
        {
            const auto now = juce::Time::getMillisecondCounter();
            const bool twice = now - lastNumpad0Ms < 500;
            lastNumpad0Ms = twice ? 0 : now;   // a third press starts a new pair
            if (twice) host.engine.returnToZero(); else host.engine.locate (host.engine.getLastPlayStart());
            return true;
        }
        case cmdToggleClick: transport->toggleClick(); return true;
        case cmdTapTempo: transport->tapTempo(); return true;
        case cmdPracticeMetronome: metronomePanel->togglePractice(); return true;
        case cmdTunerWindow: openTuner(); return true;
        case cmdPlugins: pluginManager->showManager(); return true;
        case cmdMetronomeWindow: openMetronome(); return true;
        case cmdShortcuts: showShortcutEditor(); return true;
        case cmdRecord: session->toggleRecord(); return true;
        case cmdLoop: transport->toggleLoop(); return true;
        case cmdPunch: transport->togglePunch(); return true;
        case cmdAddTrack: showSection (0); studioPage->arrange.addTrack(); return true;
        case cmdImport: showSection (0); studioPage->arrange.importAudioDialog(); return true;
        case cmdImportRaw: showSection (0); studioPage->arrange.importRawDialog(); return true;
        case cmdExport: ExportDialog::show (this, *doc, *session, host, settings); return true;
        case cmdSplit: studioPage->arrange.splitAtPlayhead(); return true;
        case cmdDuplicate: studioPage->arrange.duplicateSelection(); return true;
        case cmdCombineMidi: studioPage->arrange.combineMidiClips(); return true;
        case cmdDelete:
        {
            if (studioPage->arrange.hasSelection()) { studioPage->arrange.deleteSelection(); return true; }
            if (currentSection != 0 || session->selectedTracks.isEmpty()) return true;
            const auto tracks = session->selectedTracks;
            juce::StringArray names;
            for (auto& t : tracks) names.add (t[timeline::ids::name].toString());
            const auto text = tracks.size() == 1 ? "Delete the track \"" + names[0] + "\" and everything on it?"
                                                 : "Delete these " + juce::String (tracks.size()) + " tracks and everything on them?\n\n" + names.joinIntoString (", ");
            juce::Component::SafePointer<MainComponent> safe (this);
            juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon)
                                              .withTitle ("Delete track").withMessage (text + "\n\nYou can undo this with Ctrl+Z.")
                                              .withButton ("Delete").withButton ("Cancel"),
                                          [safe, tracks] (int r) {
                                              if (r != 1 || safe == nullptr) return;
                                              safe->session->selectedTracks.clear();
                                              safe->session->deleteTracks (tracks);
                                          });
            return true;
        }
        case cmdCopy: studioPage->arrange.copySelection (false); return true;
        case cmdCut: studioPage->arrange.copySelection (true); return true;
        case cmdPaste: studioPage->arrange.paste(); return true;
        case cmdSelectAll: studioPage->arrange.selectAll(); return true;
        case cmdAddMarker: studioPage->arrange.addMarkerAtPlayhead(); return true;
        case cmdZoomIn: studioPage->arrange.zoom (1.5); return true;
        case cmdZoomOut: studioPage->arrange.zoom (1.0 / 1.5); return true;
        case cmdZoomFit: studioPage->arrange.zoomToFit(); return true;
        case cmdAbout:
            juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                              .withIconType (juce::MessageBoxIconType::InfoIcon)
                                              .withTitle (FF_DISPLAY_NAME)
                                              .withMessage (juce::String (FF_DISPLAY_NAME "\nVersion ") + FF_VERSION_STRING
                                                            + "\n\n" + juce::String::fromUTF8 ("\xc2\xa9 ") + juce::String (juce::Time::getCurrentTime().getYear())
                                                            + " Sacred Hills Studio. All rights reserved."
                                                            + "\n\nBuilt with JUCE " + juce::SystemStats::getJUCEVersion().fromLastOccurrenceOf (" ", false, false)
                                                            + ". Heading font: Cinzel (SIL Open Font License)."
                                                            + "\n" + juce::SystemStats::getOperatingSystemName())
                                              .withButton ("OK"),
                                          nullptr);
            return true;
        default:
            if (info.commandID >= cmdSectionBase && info.commandID < cmdSectionBase + numSections)
            {
                showSection (info.commandID - cmdSectionBase);
                return true;
            }
            return false;
    }
}

juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Track", "Transport", "View", "Help" };
}

juce::PopupMenu MainComponent::getMenuForIndex (int index, const juce::String&)
{
    juce::PopupMenu m;
    auto* cm = &commandManager;
    switch (index)
    {
        case 0:
        {
            m.addCommandItem (cm, cmdNew);
            m.addCommandItem (cm, cmdOpen);
            juce::PopupMenu recent;
            doc->recent.removeNonExistentFiles();
            doc->recent.createPopupMenuItems (recent, 0x3000, true, true);
            m.addSubMenu ("Open Recent", recent, recent.getNumItems() > 0);
            m.addSeparator();
            m.addCommandItem (cm, cmdSave);
            m.addCommandItem (cm, cmdSaveAs);
            m.addCommandItem (cm, cmdReveal);
            m.addCommandItem (cm, cmdProject);
            m.addSeparator();
            m.addCommandItem (cm, cmdExport);
#if ! JUCE_MAC
            m.addSeparator();
            m.addCommandItem (cm, juce::StandardApplicationCommandIDs::quit);
#endif
            break;
        }
        case 1:
            m.addCommandItem (cm, cmdUndo);
            m.addCommandItem (cm, cmdRedo);
            m.addSeparator();
            m.addCommandItem (cm, cmdCut);
            m.addCommandItem (cm, cmdCopy);
            m.addCommandItem (cm, cmdPaste);
            m.addCommandItem (cm, cmdDuplicate);
            m.addCommandItem (cm, cmdDelete);
            m.addCommandItem (cm, cmdSelectAll);
            m.addSeparator();
            m.addCommandItem (cm, cmdSplit);
            m.addCommandItem (cm, cmdCombineMidi);
            m.addCommandItem (cm, cmdAddMarker);
            break;
        case 2:
            m.addCommandItem (cm, cmdAddTrack);
            m.addCommandItem (cm, cmdImport);
            m.addCommandItem (cm, cmdImportRaw);
            m.addSeparator();
            m.addCommandItem (cm, cmdPlugins);
            m.addSeparator();
            m.addCommandItem (cm, cmdExport);
            break;
        case 3:
            m.addCommandItem (cm, cmdPlayStop);
            m.addCommandItem (cm, cmdReturnToZero);
            m.addCommandItem (cm, cmdRecord);
            m.addSeparator();
            m.addCommandItem (cm, cmdLoop);
            m.addCommandItem (cm, cmdPunch);
            m.addSeparator();
            m.addCommandItem (cm, cmdToggleClick);
            m.addCommandItem (cm, cmdPracticeMetronome);
            m.addCommandItem (cm, cmdTapTempo);
            m.addSeparator();
            m.addCommandItem (cm, cmdTunerWindow);
            m.addCommandItem (cm, cmdMetronomeWindow);
            break;
        case 4:
            for (int i = 0; i < numSections; ++i)
                m.addCommandItem (cm, cmdSectionBase + i);
            m.addSeparator();
            m.addCommandItem (cm, cmdZoomIn);
            m.addCommandItem (cm, cmdZoomOut);
            m.addCommandItem (cm, cmdZoomFit);
            break;
        case 5:
            m.addCommandItem (cm, cmdShortcuts);
            m.addCommandItem (cm, cmdAbout);
            break;
        default: break;
    }
    return m;
}

void MainComponent::menuItemSelected (int itemId, int)
{
    if (itemId >= 0x3000 && itemId < 0x3000 + 100)
    {
        const auto f = doc->recent.getFile (itemId - 0x3000);
        withChangesHandled ([this, f] { openProject (f); });
    }
}
} // namespace ff
