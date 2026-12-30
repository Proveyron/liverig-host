// --manual-shots <folder>: opens every screen the manual shows, one after the other, and saves each
// as a PNG rendered by the app itself (no screen capture, no mouse), then quits. Run it with
// LIVERIG_DATA pointing at a separate data folder holding the demo session (tools/manual_shots.ps1),
// so the user's own rig is never touched. Plugin editors are native windows and can't be rendered
// this way; the manual keeps its editor picture from a screen capture.
#include "Rack.h"
#include "Overlay.h"
#include "Picker.h"
#include "ChainBrowser.h"

using namespace juce;

void MainComponent::manualShots (const File& folder)
{
    skipAutosave = true;
    // the picker's cards are in its pictures, not placeholders (LIVERIG_PICKER_ASYNC: as on a phone, made in the background)
    PluginPicker::bakeImmediately = SystemStats::getEnvironmentVariable ("LIVERIG_PICKER_ASYNC", {}).isEmpty();
    folder.createDirectory();

    // The window, with any popup menu (a separate desktop window) drawn on top where it is. Unless
    // `full`, the picture is cropped around what's open - a menu, a dialog - so it reads at page size.
    auto shot = [this, folder] (const String& name, bool full = false, Rectangle<int> crop = {})
    {
        auto img = createComponentSnapshot (getLocalBounds(), true, 1.0f);
        Rectangle<int> focus;
        {
            Graphics g (img);
            auto& desktop = Desktop::getInstance();
            for (int i = 0; i < desktop.getNumComponents(); ++i)
            {
                auto* c = desktop.getComponent (i);
                if (c == nullptr || c == getTopLevelComponent() || ! c->isVisible())
                    continue;
                const auto at = getLocalPoint (nullptr, c->getScreenPosition());
                g.drawImageAt (c->createComponentSnapshot (c->getLocalBounds(), true, 1.0f), at.x, at.y);
                focus = focus.isEmpty() ? c->getBounds().withPosition (at) : focus.getUnion (c->getBounds().withPosition (at));
            }
        }
        if (focus.isEmpty())   // no menu: the topmost dialog (overlay, picker, chain browser), by what's inside it
            for (int i = getNumChildComponents(); --i >= 0;)
            {
                auto* c = getChildComponent (i);
                if (! c->isVisible() || (dynamic_cast<Overlay*> (c) == nullptr && dynamic_cast<PluginPicker*> (c) == nullptr
                                         && dynamic_cast<ChainBrowser*> (c) == nullptr))
                    continue;
                for (auto* inner : c->getChildren())
                    if (inner->isVisible())
                        focus = focus.isEmpty() ? inner->getBounds() : focus.getUnion (inner->getBounds());
                focus = focus.translated (c->getX(), c->getY()).expanded (24, 24).withTrimmedTop (-30);   // + the title
                break;
            }
        else
            focus = focus.expanded (60);
        if (! crop.isEmpty())
            focus = crop;
        if (! full && ! focus.isEmpty())
            img = img.getClippedImage (focus.getIntersection (getLocalBounds()));
        auto file = folder.getChildFile (name + ".png");
        file.deleteFile();
        if (auto out = file.createOutputStream())
            PNGImageFormat().writeImageToStream (img, *out);
    };
    auto closeAll = [this]
    {
        PopupMenu::dismissAllActiveMenus();
        for (auto* c : getChildren())
            if (auto* o = dynamic_cast<Overlay*> (c))
                o->close();
        rack.picker.reset();
        rack.chains.reset();
        rack.finishRename (false);
    };
    // screen point of a spot on the rack (design units) - where a context menu would open
    auto rackPoint = [this] (Rectangle<int> r)
    {
        return rack.localPointToGlobal (r.getCentre().toFloat().transformedBy (AffineTransform::scale (rack.scale)).toInt());
    };
    auto session = engine.dataDir.getChildFile ("Sessions").getChildFile ("Demo - Show ao vivo.liverig");

    std::vector<std::function<void()>> steps = {
        [=] { closeAll(); newSession(); },
        [=] { shot ("01-sessao-vazia", true); rack.addTracksPrompt(); },
        [=] { shot ("02-adicionar-canais"); closeAll(); showAddItemsDialog(); },
        [=] { shot ("02b-adicionar-itens"); closeAll(); openSession (session); },
        [=] { shot ("03-rack", true);
              // a track with more inserts than fit: its strip scrolled two inserts to the right
              viewport.setViewPosition (0, roundToInt ((float) rack.chanRect (8).getY() * rack.scale));
              rack.scrollStrip (engine.order[10], 2.0f * (float) (rack.fxW() + RackView::GAP)); },
        [=] { const auto row = rack.chanRect (10).getUnion (rack.stripRect (10)).expanded (RackView::PAD);
              shot ("03b-rack-rolagem", false, getLocalArea (&rack, row.toFloat().transformedBy (AffineTransform::scale (rack.scale)).getSmallestIntegerContainer()));
              rack.scrollStrip (engine.order[10], -100000.0f);
              viewport.setViewPosition (0, 0);
              rack.showPicker (engine.order[3], 3); },
        [=] { shot ("04-picker"); rack.picker->setSearchText ("ssl"); },
        [=] { shot ("05-picker-busca"); PluginPicker::setSort (PluginPicker::SortKey::latency, true); rack.picker->setSearchText ({}); },
        [=] { shot ("06-picker-latencia"); PluginPicker::setSort (PluginPicker::SortKey::type, false); closeAll();
              RackView::menuAnchor = rackPoint (rack.chanRect (0)); rack.showChannelMenu (engine.order[0]); },
        [=] { shot ("07-menu-canal"); closeAll(); rack.showColours (engine.order[0]); },
        [=] { shot ("08-cores"); closeAll(); RackView::menuAnchor = rackPoint (rack.slotRect (0, 1)); rack.showSlotMenu (engine.order[0], 1); },
        [=] { shot ("09-menu-insert"); closeAll(); RackView::menuAnchor = rackPoint (rack.chanRect (6)); rack.showIOMenu (engine.order[6], true); },
        [=] { shot ("10-menu-entrada"); closeAll(); RackView::menuAnchor = rackPoint (rack.chanRect (10)); rack.showIOMenu (engine.order[10], false); },
        [=] { shot ("11-menu-saida"); closeAll(); rack.startRename (2); },
        [=] { shot ("12-renomear", false, { 0, 0, 700, 260 }); closeAll(); showMatrix(); },
        [=] { shot ("13-matriz-in"); if (matrix != nullptr) matrix->showTab (false); },
        [=] { shot ("14-matriz-out"); closeAll(); rack.showChains (engine.order[1]); },
        [=] { shot ("15-chains"); closeAll(); rack.askName ("Salvar chain"_t, engine.channel (engine.order[1]).name, {}); },
        [=] { shot ("16-salvar-chain"); closeAll(); rack.selectClick (engine.order[2], {}); rack.selectClick (engine.order[5], ModifierKeys::shiftModifier); },
        [=] { shot ("17-selecao", false, { 0, 0, 900, 470 }); showMixer (true); },
        [=] { shot ("18-mixer-selecao", true); rack.clearSelection(); mixer.repaint(); },
        [=] { shot ("19-mixer", true); showMixer (false); showSessionMenu(); },
        [=] { shot ("20-menu-sessao"); closeAll(); showAudioSettings(); },
        [=] { shot ("21-audio");
              // the buffer-size list open: every size must be reachable (columns in touch mode)
              std::function<ComboBox* (Component&)> find = [&] (Component& c) -> ComboBox*
              {
                  if (auto* cb = dynamic_cast<ComboBox*> (&c); cb != nullptr && cb->getNumItems() > 4 && cb->getItemText (0).containsIgnoreCase ("sample"))
                      return cb;
                  for (auto* child : c.getChildren())
                      if (auto* f = find (*child)) return f;
                  return nullptr;
              };
              if (auto* cb = find (*this)) cb->showPopup();
              // touch mode: the Buffer button opens its grid
              std::function<Button* (Component&)> findButton = [&] (Component& c) -> Button*
              {
                  if (auto* b = dynamic_cast<Button*> (&c); b != nullptr && b->getButtonText().startsWith ("Buffer:"))
                      return b;
                  for (auto* child : c.getChildren())
                      if (auto* f = findButton (*child)) return f;
                  return nullptr;
              };
              if (auto* b = findButton (*this)) b->triggerClick(); },
        [=] { shot ("21b-buffer"); PopupMenu::dismissAllActiveMenus(); closeAll(); showPluginManager(); },
        [=] { shot ("22-plugins"); closeAll(); showAbout(); },
        [=] { shot ("23-sobre"); closeAll(); rack.deleteTrack (engine.order[13]); },
        [=] { shot ("25-excluir-canal"); closeAll(); confirmDiscard ({}); },
        [=] { shot ("26-salvar-antes"); closeAll(); rack.openEditor (engine.order[7], 1); },   // LiveRig Comp on Bass DI, mix 60%
        [=] { shot ("27-plugin-mix"); closeAll(); RackView::menuAnchor = rackPoint (rack.slotRect (2, 0)); rack.showSlotMenu (engine.order[2], 0); },
        [=] { shot ("28-menu-sidechain"); closeAll(); RackView::menuAnchor = { -1, -1 };
              rack.showPicker (engine.order[3], 3); rack.picker->setSearchText ("LiveRig"); },
        [=] { shot ("29-picker-liverig"); closeAll(); rack.openEditor (engine.order[11], 0); },   // LR Opto Leveler on Backing Vox
        [=] { shot ("30-painel-opto"); closeAll(); rack.openEditor (engine.order[8], 1); },       // LR Space Tape Echo on Guitar
        [=] { shot ("31-painel-echo"); closeAll(); rack.openEditor (engine.order[9], 0); },   // LR Hall 480 on Keys
        [=] { shot ("32-painel-hall"); closeAll(); showRecorder(); },
        [=] { shot ("33-gravar"); closeAll(); },
        // buses: the first one added takes an insert through the same picker a click opens
        [=] { closeAll(); engine.addBus(); engine.addBus(); rack.updateSize(); rack.changed(); showMixer (true);
              // SOF colour check: Main LR takes the master colour, the inactive buses show theirs at 20%
              if (const int m = engine.masterChannel(); m >= 0) engine.channel (m).colour = 0;
              engine.channel (engine.busChannel (0)).colour = 3;
              engine.channel (engine.busChannel (1)).colour = 8;
              rack.selectMixerChannel (engine.busChannel (0), {});   // buses are selectable too
              mixer.repaint(); },
        [=] { shot ("34-mixer-buses", true); },
        [=] { closeAll(); rack.showInsertAddMenu (engine.busChannel (0), 0); },
        [=] { shot ("35-bus1-menu"); },
        [=] { closeAll(); rack.showPicker (engine.busChannel (0), 0); rack.picker->setSearchText ("Gate"); },
        [=] { shot ("36-bus1-picker"); rack.picker->pickMatchingForTest ("LiveRig Gate"); },
        [=] { shot ("37-bus1-inserted", true);
              const auto name = engine.channel (engine.busChannel (0)).slots[0].name;
              folder.getChildFile ("bus1-report.txt").replaceWithText (name.isEmpty() ? "FAIL" : "PASS " + name); },
        // bus SOF: track strips show PRE + pan, buses show OUT + spacer -- the faders must line up
        [=] { rack.closeAllEditors(); setSofBus (0); },
        [=] { shot ("38-sof-faders", true); },
        [=] { setSofBus (-1); },
        // the touch mixer's single insert row: every insert of the track in one list
        [=] { closeAll(); mixer.showInsertList (engine.order[2]); },
        [=] { shot ("39-inserts-modal"); },
        // Alt-click removes an insert without opening its editor; new channels start blue afterwards.
        [=]
        {
            closeAll();
            const bool touch = touchUi();
            touchUi() = false;
            const int ch = engine.order[0];
            const int before = engine.channel (ch).slots.size();
            const auto design = rack.slotRect (0, 0).toFloat().transformedBy (AffineTransform::scale (rack.scale));
            const auto pos = design.getCentre();
            const auto now = Time::getCurrentTime();
            MouseEvent altClick (Desktop::getInstance().getMainMouseSource(), pos, ModifierKeys::altModifier,
                                 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &rack, &rack, now, pos, now, 1, false);
            rack.mouseDown (altClick);
            rack.mouseUp (altClick);
            touchUi() = touch;
            const bool removed = engine.channel (ch).slots.size() < before;
            folder.getChildFile ("alt-remove-report.txt").replaceWithText (removed ? "PASS Alt-click removes insert" : "FAIL Alt-click did not remove insert");
            newSession(); engine.addTrack(); engine.addTrack(); showMixer (true);
        },
        [=] { shot ("40-new-track-blue", true); },
        [=] { closeAll(); showPhoneMenu(); },
        [=] { shot ("41-gear-menu", true); },
        // integration checks: VCA follows the active SOF target, mute groups persist and flag members
        [=]
        {
            closeAll(); newSession();
            const int a = engine.addTrack(), b = engine.addTrack();
            engine.addBus();
            rack.clearSelection();
            rack.selectMixerChannel (a, {});
            rack.selectMixerChannel (b, ModifierKeys::shiftModifier);
            const bool shiftRange = rack.isSelected (a) && rack.isSelected (b) && rack.selectedCount() == 2;
            rack.selectMixerChannel (b, ModifierKeys::commandModifier);
            const bool commandToggle = rack.isSelected (a) && ! rack.isSelected (b) && rack.selectedCount() == 1;
            rack.clearSelection();
            const int group = engine.addGroup();
            engine.toggleGroupMember (group, a); engine.toggleGroupMember (group, b);
            engine.setSend (a, 0, Decibels::decibelsToGain (-6.0f));
            engine.setSend (b, 0, Decibels::decibelsToGain (-6.0f));
            engine.setGroupDb (group, 3.0f, -1);
            const float mainGain = engine.channel (a).gain.load();
            engine.setGroupDb (group, 6.0f, 0);
            const bool sendMoved = std::abs (Decibels::gainToDecibels (engine.sendLevel (a, 0)) - (-3.0f)) < 0.1f;
            const bool mainUntouched = std::abs (engine.channel (a).gain.load() - mainGain) < 1e-5f;
            const int mg = engine.addMuteGroup();
            engine.toggleMuteGroupMember (mg, a); engine.toggleMuteGroupMember (mg, b);
            engine.setMuteGroupActive (mg, true);
            auto saved = engine.saveRig();
            auto* savedGroups = saved->getChildByName ("MUTEGROUPS");
            engine.setMuteGroupActive (mg, false);
            if (savedGroups != nullptr) engine.applyMuteGroups (*savedGroups);
            const bool muteRestored = engine.muteGroup (mg).active && engine.mutedByGroup (a) && engine.mutedByGroup (b);
            folder.getChildFile ("group-mute-report.txt").replaceWithText (
                String (sendMoved && mainUntouched && muteRestored ? "PASS" : "FAIL")
                + " bus-send-group=" + String (sendMoved ? "PASS" : "FAIL") + " main-isolated=" + String (mainUntouched ? "PASS" : "FAIL")
                + " mute-persistence=" + String (muteRestored ? "PASS" : "FAIL")
                + " shift-range=" + String (shiftRange ? "PASS" : "FAIL")
                + " ctrl-toggle=" + String (commandToggle ? "PASS" : "FAIL"));
            showMixer (true);
            setSofBus (0);
            rack.changed(); mixer.repaint();
        },
        [=] { shot ("42-mute-groups", true); showMuteGroupsMenu(); },
        [=] { shot ("42b-mute-groups-grid", true); closeAll(); mixer.showMuteGroupBinder (0); },
        [=] { shot ("43-mute-group-binder"); closeAll(); showPhoneMenu(); },
        [=] { shot ("44-mute-group-menu", true); closeAll(); },
        // the remaining dialogs, for the visual review set
        [=] { closeAll(); showViewsPanel(); },
        [=] { shot ("45-views"); closeAll(); mixer.openGroupBinder (0); },
        [=] { shot ("46-group-binder"); closeAll(); if (engine.numAux() == 0) engine.addAux(); rack.updateSize(); mixer.repaint(); if (engine.numAux() > 0) mixer.showAuxSendModal (engine.order[0], 0); },
        [=] { shot ("47-aux-send"); closeAll(); addGroupsPrompt(); },
        [=] { shot ("48-add-groups"); closeAll(); autoRoute(); },
        [=] { shot ("49-route-confirm"); closeAll(); showRemote(); },
        [=] { shot ("50-remote"); closeAll(); stressButton(); },
        [=] { shot ("51-stress"); closeAll(); },
    };

    auto index = std::make_shared<size_t> (0);
    runner.start ([steps, index]() -> int
    {
        if (*index >= steps.size())
        {
            JUCEApplication::getInstance()->systemRequestedQuit();
            return -1;
        }
        steps[(*index)++]();
        return 900;   // let menus and dialogs open and paint
    });
}
