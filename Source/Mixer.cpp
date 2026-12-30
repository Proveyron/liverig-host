#include "Rack.h"
#include "Overlay.h"
#include "Ui24R.h"

using namespace juce;
using namespace Palette;

// JUCE's text shaper dereferences the string's character pointer. A null string (which can
// survive in a session or arrive through automation) would crash inside drawFittedText, so
// every dynamic label is checked before it reaches the shaper.
static String safeLabel (const String& s, const String& fallback = {})
{
    return s.getCharPointer().getAddress() != nullptr ? s : fallback;
}

// Fader law: console-like, most of the travel around 0 dB. Points are (position, dB);
// position 0 is -inf.
static const float faderLaw[][2] = { { 0.0f, -100.0f }, { 0.04f, -60.0f }, { 0.16f, -40.0f }, { 0.30f, -30.0f }, { 0.45f, -20.0f },
                                     { 0.60f, -10.0f }, { 0.69f, -5.0f }, { 0.78f, 0.0f }, { 0.89f, 6.0f }, { 1.0f, 12.0f } };
static constexpr int lawPoints = (int) (sizeof (faderLaw) / sizeof (faderLaw[0]));

float MixerView::faderPosToDb (float pos)
{
    pos = jlimit (0.0f, 1.0f, pos);
    if (pos <= 0.0f)
        return -100.0f;
    for (int i = 1; i < lawPoints; ++i)
        if (pos <= faderLaw[i][0])
        {
            const float t = (pos - faderLaw[i - 1][0]) / (faderLaw[i][0] - faderLaw[i - 1][0]);
            if (i == 1)   // -inf to -60: fade the gain itself so the bottom of the travel isn't a cliff
                return Decibels::gainToDecibels (t * Decibels::decibelsToGain (-60.0f), -100.0f);
            return faderLaw[i - 1][1] + t * (faderLaw[i][1] - faderLaw[i - 1][1]);
        }
    return 12.0f;
}

float MixerView::dbToFaderPos (float db){
    if (db <= -100.0f)
        return 0.0f;
    if (db < -60.0f)
        return faderLaw[1][0] * Decibels::decibelsToGain (db) / Decibels::decibelsToGain (-60.0f);
    for (int i = 2; i < lawPoints; ++i)
        if (db <= faderLaw[i][1])
            return faderLaw[i - 1][0] + (db - faderLaw[i - 1][1]) / (faderLaw[i][1] - faderLaw[i - 1][1]) * (faderLaw[i][0] - faderLaw[i - 1][0]);
    return 1.0f;
}

static float gainToDb (float gain);
static float dbToGain (float db);

int MixerView::gainInputFor (int ch) const
{    if (! gainMode || ui24R == nullptr || ! ui24R->isConnected()) return 0;
    if (ch < 0 || ch >= engine.numChannels()) return 0;
    const int inL = engine.channel (ch).inL.load();
    return inL >= 10 && inL < 32 ? inL - 9 : 0;   // In 11 -> physical input 1
}

float MixerView::faderPosForChannel (int ch) const
{
    const int hw = gainInputFor (ch);
    if (hw > 0 && ui24R->hasGain (hw))
        return jlimit (0.0f, 1.0f, (ui24R->gainDb (hw) - Ui24RClient::minGainDb)
                                    / (Ui24RClient::maxGainDb - Ui24RClient::minGainDb));
    return dbToFaderPos (faderDbForChannel (ch));
}

float MixerView::faderDbForChannel (int ch) const
{
    const int hw = gainInputFor (ch);
    if (hw > 0)
        return ui24R->hasGain (hw) ? ui24R->gainDb (hw) : 0.0f;
    return gainToDb (faderValue (ch));
}

void MixerView::setFaderPosForChannel (int ch, float pos)
{
    const int hw = gainInputFor (ch);
    if (hw > 0)
    {
        const float db = Ui24RClient::minGainDb + jlimit (0.0f, 1.0f, pos)
                                              * (Ui24RClient::maxGainDb - Ui24RClient::minGainDb);
        ui24R->setGainDb (hw, db);
        return;
    }
    setFaderValue (ch, dbToGain (faderPosToDb (pos)));
}

static float gainToDb (float gain) { return gain <= 0.0f ? -100.0f : Decibels::gainToDecibels (gain, -100.0f); }
static float dbToGain (float db) { return db <= -100.0f ? 0.0f : Decibels::decibelsToGain (db); }
static String dbText (float db) { return db <= -100.0f ? String ("-inf") : (db > 0.05f ? "+" : "") + String (db, 1); }

static float meterNormMixer (float peak)
{
    const float db = Decibels::gainToDecibels (peak, -60.0f);
    return jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f);   // -60 .. +6 dBFS
}

static float pillRadius (Rectangle<float> pill) { return jmin (pill.getHeight() / 2.0f, 7.0f); }

//==============================================================================
MixerView::MixerView (Engine& e, RackView& r, ThumbStore& t) : engine (e), rack (r), thumbs (t)
{
    setOpaque (true);
    nameEditor.setColour (TextEditor::backgroundColourId, dark);
    nameEditor.setColour (TextEditor::textColourId, text);
    nameEditor.setColour (TextEditor::outlineColourId, blue);
    nameEditor.setColour (TextEditor::focusedOutlineColourId, blue);
    nameEditor.setFont (FontOptions (12.5f, Font::bold));
    nameEditor.setIndents (4, 1);
    nameEditor.onReturnKey = [this] { finishRename (true); };
    nameEditor.onEscapeKey = [this] { finishRename (false); };
    nameEditor.onFocusLost = [this] { if (! nameEditor.hasKeyboardFocus (true)) finishRename (true); };
    nameEditor.onTab = [this]
    {
        const int startRow = renamingRow;
        const bool wasGroup = renamingGroup >= 0;
        const bool wasBus = renamingCh >= 0 && engine.isBus (renamingCh);
        int next = -1;
        if (startRow >= 0)
            for (int r = startRow + 1; r < rowCount(); ++r)
            {
                if (wasGroup) { if (groupAt (r) >= 0) { next = r; break; } }
                else
                {
                    const int ch = channelAt (r);
                    if (ch >= 0 && engine.isBus (ch) == wasBus) { next = r; break; }
                }
            }
        finishRename (true);
        if (next >= 0)
        {
            SafePointer<MixerView> self (this);
            MessageManager::callAsync ([self, next]
            {
                if (self != nullptr) self->startRename (next);
            });
        }
    };
    addChildComponent (nameEditor);
}

void MixerView::updateSize (int viewportWidth, int viewportHeight)
{
    setSize (jmax (viewportWidth, contentWidth()), jmax (viewportHeight, visiblePills < 10 ? 280 : 520));   // a phone: fit its short screen
    repaint();
}

int MixerView::rowForChannel (int ch) const
{
    for (int r = 0; r < rowCount(); ++r)
        if (channelAt (r) == ch) return r;
    return -1;
}

void MixerView::repaintChannels (const std::vector<int>& chans)
{
    for (int ch : chans)
        if (const int row = rowForChannel (ch); row >= 0)
            repaint (stripRect (row).expanded (2));   // a little wider than the strip: its border and shadow
    if (const int pinned = rowCount() - 1; pinned >= 0)
        repaint (stripRect (pinned).expanded (2));   // a channel repaint must never leave the pinned master blank
}

// the strip under the cursor and the place in it: an insert dragged sideways can land on another track
MixerView::DropTarget MixerView::dropTargetFor (Point<int> pos) const
{
    DropTarget t;
    if (rowCount() <= 0)
        return t;
    t.row = jlimit (0, rowCount() - 1, (pos.x - PAD + (STRIP_W + GAP) / 2) / (STRIP_W + GAP));
    if (const int pinned = rowCount() - 1; pinned >= 0 && stripRect (pinned).contains (pos))
        t.row = pinned;   // the pinned master is on top
    if (groupAt (t.row) >= 0)
        return t;   // a group takes no inserts
    t.ch = channelAt (t.row);
    const auto a = pillsArea (t.row);
    const int step = pillH() + PILL_GAP;
    const int n = (int) engine.channel (t.ch).slots.size();
    t.slot = jlimit (0, jmax (0, n - 1), (pos.y - a.getY() + roundToInt (pillScroll (t.ch)) + step / 2) / step);
    return t;
}

void MixerView::fitChannelState()
{
    const auto n = (size_t) engine.numChannels();
    if (meterL.size() < n)
    {
        meterL.resize (n, 0.0f);
        meterR.resize (n, 0.0f);
        scrollY.resize (n, 0.0f);
    }
    if (groupScroll.size() != (size_t) engine.numGroups())
        groupScroll.resize ((size_t) engine.numGroups(), 0.0f);
    for (size_t i = 0; i < groupScroll.size(); ++i)
        groupScroll[i] = jmin (groupScroll[i], maxGroupScroll ((int) i));
}

void MixerView::scrollPills (int ch, float delta)
{
    fitChannelState();
    auto& y = scrollY[(size_t) ch];
    const float next = jlimit (0.0f, maxPillScroll (ch), y + delta);
    if (std::abs (next - y) < 0.01f)
        return;
    y = next;
    if (const int row = rowForChannel (ch); row >= 0)
        repaint (pillsArea (row));
}

void MixerView::moved()
{
    const int last = rowCount() - 1;
    if (last < 0) return;
    const auto r = stripRect (last);
    if (r != lastMasterRect)
    {
        repaint (lastMasterRect.expanded (8));
        repaint (r.expanded (8));
        lastMasterRect = r;
    }
}

void MixerView::paint (Graphics& g)
{
    fitChannelState();
    g.fillAll (bg);
    const auto area = g.getClipBounds();
    const int pinned = rowCount() - 1;
    const auto pinnedRect = pinned >= 0 ? stripRect (pinned) : Rectangle<int>();
    const int contentRight = pinnedRect.isEmpty() ? area.getRight() : pinnedRect.getX() - GAP / 2;
    {
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area.withRight (jmax (area.getX(), contentRight)));
        const int first = jmax (0, (area.getX() - PAD) / (STRIP_W + GAP));
        const int last = jmin (pinned - 1, (area.getRight() - PAD) / (STRIP_W + GAP));
        for (int row = first; row <= last; ++row)
        {
            if (row >= 0 && stripRect (row).intersects (area))
            {
                if (const int grp = groupAt (row); grp >= 0) paintGroupStrip (g, grp, row);
                else paintStrip (g, row);
            }
        }
    }

    if (draggingRow && pressed.row >= 0)
    {
        int target = jlimit (0, engine.visibleChannels, (rowDragPos.x - PAD + (STRIP_W + GAP) / 2) / (STRIP_W + GAP));
        if (target > pressed.row) --target;
        const int x = PAD + target * (STRIP_W + GAP) - GAP / 2;
        g.setColour (sel);
        g.fillRect (x - 1, PAD, 3, getHeight() - 2 * PAD);
        // the transparent box that follows the cursor
        auto ghost = Rectangle<int> (STRIP_W, 60).withCentre (rowDragPos);
        g.setColour (sel.withAlpha (0.25f));
        g.fillRoundedRectangle (ghost.toFloat(), 4.0f);
        g.setColour (sel);
        g.drawRoundedRectangle (ghost.toFloat(), 4.0f, 1.5f);
        g.setFont (FontOptions (12.0f, Font::bold));
        g.drawText (engine.channel (channelAt (pressed.row)).name, ghost.reduced (8, 0), Justification::centred, true);
    }

    if (draggingInsert && pressed.row >= 0)
    {
        // the strip the insert would land on: its own, or another track's
        const auto t = dropTargetFor (insertDragPos);
        const auto a = pillsArea (t.row);
        const int step = pillH() + PILL_GAP;
        const int y = a.getY() + t.slot * step - roundToInt (pillScroll (t.ch)) - PILL_GAP / 2;
        g.setColour (sel);
        g.fillRect (a.getX(), y, a.getWidth(), 3);
        // the transparent box that follows the cursor
        auto ghost = Rectangle<int> (a.getWidth(), pillH()).withCentre (insertDragPos);
        g.setColour (sel.withAlpha (0.25f));
        g.fillRoundedRectangle (ghost.toFloat(), 4.0f);
        g.setColour (sel);
        g.drawRoundedRectangle (ghost.toFloat(), 4.0f, 1.5f);
        g.setFont (FontOptions (11.5f, Font::bold));
        g.drawText (engine.channel (pressed.ch).slots[pressed.slot].name, ghost.reduced (6, 0), Justification::centred, true);
    }

    if (pinned >= 0)
    {
        // a solid gutter under the pinned master: overflowed strips stop before it instead of showing behind it
        g.setColour (bg);
        g.fillRect (getLocalBounds().withLeft (jmax (0, pinnedRect.getX() - GAP / 2)));
        if (pinnedRect.intersects (area))
            paintStrip (g, pinned);
    }
    lastMasterRect = stripRect (rowCount() - 1);
}

void MixerView::paintStrip (Graphics& g, int row)
{
    const int ch = channelAt (row);
    auto& c = engine.channel (ch);
    const bool on = c.isBus || c.isAux || c.isMatrix || c.active;
    const auto strip = stripRect (row);
    const auto tag = c.colour >= 0 && c.colour < numChannelColours ? channelColours[c.colour] : (on ? blue.darker (0.35f) : header);
    g.setColour ((on ? card : cardDim).interpolatedWith (tag, c.colour >= 0 ? 0.08f : 0.0f));
    g.fillRoundedRectangle (strip.toFloat(), 4.0f);
    const bool selected = rack.isSelected (ch);
    if (selected)
    {
        g.setColour (sel.withAlpha (0.10f));
        g.fillRoundedRectangle (strip.toFloat(), 4.0f);
    }

    // colour tab with the track number (double-click: colours), then the name
    auto tab = tabRect (row).toFloat();
    g.setColour (tag);
    g.fillRoundedRectangle (tab, 4.0f);
    g.fillRect (tab.withTrimmedTop (12.0f));
    g.setColour (Colours::white);
    g.setFont (FontOptions (12.5f, Font::bold));
    // every strip's colour ribbon carries its real name (tracks, groups, buses, aux, matrices, master)
    const String tabText = safeLabel (c.name, "?") + (c.stereo ? " ST" : "");
    g.drawFittedText (tabText, tab.toNearestInt().reduced (4, 0), Justification::centred, 1, 0.7f);

    if (touchStripLayout (row))
    {
        // top: the channel's input (tracks) or output (buses/aux/matrices); tap opens the I/O sets
        const bool outSide = engine.isBus (ch) || engine.isAux (ch) || engine.isMatrix (ch);
        String source = rack.ioLabel (c, ! outSide);
        if (source.isEmpty() || source.endsWithChar ('-')) source = "None";
        g.setColour (dim);
        g.setFont (FontOptions (11.5f, Font::bold));
        g.drawFittedText (safeLabel (source, "None"), sourceRect (row), Justification::centred, 1, 0.8f);

        if (canPafl (row) && ! hasTap (row))   // a SOF tap replaces the PAFL key when present
        {
            const bool on = engine.isPafl (ch);
            const auto pr = paflRect (row).toFloat();
            g.setColour (on ? amber : off);   // unlit: the same grey as M
            g.fillRoundedRectangle (pr, 4.0f);
            g.setColour (on ? Colours::black.withAlpha (0.75f) : dim);
            g.setFont (FontOptions (11.5f, Font::bold));
            g.drawText ("PAFL", paflRect (row), Justification::centred, false);
        }
        g.setColour (dim.withAlpha (0.8f));
        g.setFont (FontOptions (10.0f, Font::bold));
        g.drawFittedText (safeLabel (c.name), bottomNameRect (row), Justification::centred, 1, 0.75f);
    }

    if (! touchUi())
    {
        // the pills scroll inside their own area; a fade marks inserts hidden above or below
        const auto pills = pillsArea (row);
        scrollY[(size_t) ch] = jmin (scrollY[(size_t) ch], maxPillScroll (ch));
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (pills);
        const auto sends = auxSendSlots (ch);
        const int slots = c.slots.size(), total = slots + (int) sends.size();
        for (int s = 0; s < total; ++s)
            if (pillRect (row, s).intersects (pills))
            {
                if (s < slots) paintPill (g, row, s);
                else paintAuxPill (g, row, sends[(size_t) (s - slots)]);
            }
        const auto base = (on ? card : cardDim);
        if (pillScroll (ch) > 0.5f)
        {
            g.setGradientFill (ColourGradient (base, 0.0f, (float) pills.getY(), base.withAlpha (0.0f), 0.0f, (float) pills.getY() + 18.0f, false));
            g.fillRect (pills.withHeight (18));
        }
        if (pillScroll (ch) < maxPillScroll (ch) - 0.5f)
        {
            g.setGradientFill (ColourGradient (base.withAlpha (0.0f), 0.0f, (float) pills.getBottom() - 18.0f, base, 0.0f, (float) pills.getBottom(), false));
            g.fillRect (pills.withTop (pills.getBottom() - 18));
        }
    }

    // every track has a pan slider; buses/aux use their output patch instead
    if (hasPan (row))
    {
        const auto pr = panRect (row);
        g.setColour (meterBg);
        g.fillRoundedRectangle (pr.toFloat(), 3.0f);
        g.setColour (off);
        g.setColour (dim.withAlpha (0.8f));
        g.fillRect (pr.getCentreX(), pr.getY() + 3, 1, pr.getHeight() - 6);
        g.fillRect (pr.getX() + pr.getWidth() / 4, pr.getCentreY() - 1, 1, 3);
        g.fillRect (pr.getX() + 3 * pr.getWidth() / 4, pr.getCentreY() - 1, 1, 3);
        g.setColour (dim.withAlpha (0.85f));
        g.setFont (FontOptions (8.0f, Font::bold));
        g.drawText ("L", pr.getX() + 3, pr.getY(), 10, pr.getHeight(), Justification::centredLeft, false);
        g.drawText ("R", pr.getRight() - 13, pr.getY(), 10, pr.getHeight(), Justification::centredRight, false);
        const float pan = c.pan.load (std::memory_order_relaxed);
        const int cx = pr.getX() + roundToInt ((pan + 1.0f) * 0.5f * (float) pr.getWidth());
        g.setColour (amber.withAlpha (0.65f));
        const int centre = pr.getCentreX();
        g.fillRoundedRectangle (Rectangle<int> (jmin (centre, cx), pr.getCentreY() - 1, std::abs (cx - centre), 2).toFloat(), 1.0f);
        g.setColour (amber);
        g.fillRoundedRectangle (Rectangle<int> (cx - 4, pr.getY(), 8, pr.getHeight()).toFloat(), 3.0f);
        g.setColour (Colours::black.withAlpha (0.35f));
        g.drawRoundedRectangle (Rectangle<int> (cx - 4, pr.getY(), 8, pr.getHeight()).toFloat(), 3.0f, 1.0f);
    }

    if (hasOut (row))   // bus output, right on the strip (the same choices as its context menu)
    {
        const auto orr = outRect (row);
        const int ol = c.outL.load(), or2 = c.outR.load();
        const bool routed = ol >= 0 || or2 >= 0;
        g.setColour (routed ? blue.darker (0.2f) : meterBg);
        g.fillRoundedRectangle (orr.toFloat(), 3.0f);
        g.setColour (routed ? Colours::white : dim);
        g.setFont (FontOptions (10.0f, Font::bold));
        const String text = ! routed ? String ("OUT -")
                                     : c.stereo ? "OUT " + String (ol + 1) + "/" + String (or2 + 1)
                                                : "OUT " + String (ol + 1);
        g.drawText (text, orr, Justification::centred, true);
    }

    if (hasIO (row))   // main: the room the SOF's PRE/POST key would use, as IN and OUT
    {
        auto paintIO = [&] (Rectangle<int> r, bool input)
        {
            const bool set = input ? (c.inL.load() >= 0 || c.inR.load() >= 0)
                                   : (c.outL.load() >= 0 || c.outR.load() >= 0);
            g.setColour (set ? blue.darker (0.2f) : meterBg);
            g.fillRoundedRectangle (r.toFloat(), 3.0f);
            g.setColour (set ? Colours::white : dim);
            g.setFont (FontOptions (9.5f, Font::bold));
            g.drawFittedText (safeLabel (rack.ioLabel (c, input)), r, Justification::centred, 1, 0.7f);
        };
        paintIO (inRect (row), true);
        paintIO (outTrackRect (row), false);
    }

    if (hasTap (row))   // sends on fader: this channel's tap point for the selected bus
    {
        const auto tr = tapRect (row);
        const bool pre = matrixSource (ch) ? engine.matrixSendPre (ch, sofMatrix) : engine.sendPre (ch, sofBus);
        g.setColour (pre ? blue.darker (0.2f) : meterBg);
        g.fillRoundedRectangle (tr.toFloat(), 3.0f);
        g.setColour (pre ? Colours::white : dim);
        g.setFont (FontOptions (10.0f, Font::bold));
        g.drawText (pre ? "PRE" : "POST", tr, Justification::centred, false);
    }

    // dB scale, track and cap (GAIN mode: the console preamp range -6..+57 dB)
    const auto track = faderTrack (row);
    g.setFont (FontOptions (9.5f));
    const float normalScale[] = { 12.0f, 6.0f, 0.0f, -5.0f, -10.0f, -20.0f, -30.0f, -40.0f, -60.0f };
    const float gainScale[] = { 57.0f, 50.0f, 40.0f, 30.0f, 20.0f, 10.0f, 0.0f, -6.0f };
    const int count = gainMode ? 8 : 9;
    for (int i = 0; i < count; ++i)
    {
        const float dbv = gainMode ? gainScale[i] : normalScale[i];
        const float pos = gainMode ? (dbv - Ui24RClient::minGainDb) / (Ui24RClient::maxGainDb - Ui24RClient::minGainDb)
                                   : dbToFaderPos (dbv);
        const int y = capYFor (track, pos);
        g.setColour (std::abs (dbv) < 0.05f ? text : dim);
        g.drawText (dbv > 0 ? "+" + String ((int) dbv) : String ((int) dbv), strip.getX() + 2, y - 6, 26, 12, Justification::centredRight, false);
        g.setColour (off);
        g.fillRect (track.getX() - 8, y, 5, 1);
    }
    g.setColour (meterBg);
    g.fillRoundedRectangle (track.toFloat(), 3.0f);

    const float db = faderDbForChannel (ch);
    const int capY = capYFor (track, faderPosForChannel (ch));
    g.setColour (blue.withAlpha (0.35f));
    g.fillRoundedRectangle (track.withTop (capY).reduced (1, 0).toFloat(), 2.0f);   // rounded at the bottom too
    auto cap = Rectangle<float> (26.0f, capHeight).withCentre ({ (float) track.getCentreX(), (float) capY });
    g.setColour (header.brighter (0.15f));
    g.fillRoundedRectangle (cap, 3.0f);
    g.setColour (Colours::black.withAlpha (0.4f));
    g.drawRoundedRectangle (cap, 3.0f, 1.0f);
    g.setColour (Colours::black.withAlpha (0.25f));
    g.fillRect (cap.withSizeKeepingCentre (18.0f, 1.0f).translated (0.0f, -10.0f));
    g.fillRect (cap.withSizeKeepingCentre (18.0f, 1.0f).translated (0.0f, 10.0f));
    g.setColour (Colours::white);
    g.fillRect (cap.withSizeKeepingCentre (20.0f, 2.0f));

    paintMeter (g, row);

    // value and mute
    const auto dbr = dbRect (row);
    g.setColour (meterBg);
    g.fillRoundedRectangle (dbr.toFloat(), 3.0f);
    g.setColour (std::abs (db) < 0.05f ? dim : amber);
    g.setFont (FontOptions (11.5f, Font::bold));
    g.drawText (gainMode ? ((db > 0.05f ? "+" : "") + String (roundToInt (db)) + " dB")
                         : dbText (db) + " dB", dbr, Justification::centred, false);

    const auto m = muteKeyRect (row);
    const bool groupMuted = c.muteGroupActive.load (std::memory_order_relaxed);
    const bool groupFlash = groupMuted && (Time::getMillisecondCounter() / 350) % 2 == 0;
    g.setColour (c.mute ? mute : groupFlash ? amber : off);
    g.fillRoundedRectangle (m.toFloat(), 3.0f);
    g.setColour (c.mute || groupFlash ? Colours::white : dim);
    g.setFont (FontOptions (12.5f, Font::bold));
    g.drawText ("M", m, Justification::centred, false);

    if (! touchUi() && canPafl (row))
    {
        const auto p = paflRect (row);
        const bool on = engine.isPafl (ch);
        g.setColour (on ? amber : off);
        g.fillRoundedRectangle (p.toFloat(), 3.0f);
        g.setColour (on ? Colours::black.withAlpha (0.75f) : dim);
        g.setFont (FontOptions (9.5f, Font::bold));
        g.drawText ("PAFL", p, Justification::centred, false);
    }

    if (selected)
    {
        g.setColour (sel);
        g.drawRoundedRectangle (strip.toFloat().reduced (0.75f), 4.0f, 1.5f);
    }
}

void MixerView::paintGroupStrip (Graphics& g, int gi, int row)
{
    auto& grp = engine.group (gi);
    const auto strip = stripRect (row);
    const auto tabColour = grp.colour >= 0 && grp.colour < numChannelColours ? channelColours[grp.colour] : blue.darker (0.35f);
    g.setColour (grp.colour >= 0 ? card.interpolatedWith (tabColour, 0.08f) : card);
    g.fillRoundedRectangle (strip.toFloat(), 4.0f);

    auto tab = tabRect (row).toFloat();
    g.setColour (tabColour);
    g.fillRoundedRectangle (tab, 4.0f);
    g.fillRect (tab.withTrimmedTop (12.0f));
    g.setColour (Colours::white);
    g.setFont (FontOptions (12.5f, Font::bold));
    g.drawFittedText (safeLabel (grp.name), tab.toNearestInt().reduced (4, 0), Justification::centred, 1, 0.7f);

    // the "inserts" of a group are its member tracks; the + after them opens the binder
    for (int i = 0; i < (int) grp.members.size(); ++i)
    {
        const auto r = groupCardRect (row, i);
        const auto area = groupMemberArea (row);
        if (! r.intersects (area))
            continue;
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area);
        g.setColour (cardDim);
        g.fillRoundedRectangle (r.toFloat(), 4.0f);
        g.setColour (blue.withAlpha (0.45f));
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 4.0f, 1.0f);
        g.setColour (text);
        g.setFont (FontOptions (14.0f, Font::bold));
        const int ch = grp.members[(size_t) i];
        g.drawFittedText (safeLabel (ch >= 0 && ch < engine.numChannels() ? engine.channel (ch).name : String ("?")),
                          r.reduced (5, 0), Justification::centred, 1, 0.7f);
    }
    const auto plus = groupPlusRect (row);
    const auto area = groupMemberArea (row);
    if (plus.intersects (area))
    {
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area);
        g.setColour (cardDim.withAlpha (0.4f));
        g.fillRoundedRectangle (plus.toFloat(), 4.0f);
        Path outline;
        outline.addRoundedRectangle (plus.toFloat().reduced (0.5f), 4.0f);
        const float dash[] = { 4.0f, 3.0f };
        PathStrokeType (1.0f).createDashedStroke (outline, outline, dash, 2);
        g.setColour (blue.withAlpha (0.65f));
        g.fillPath (outline);
        g.setColour (blue);
        g.setFont (FontOptions (32.0f));
        g.drawText ("+", plus, Justification::centred, false);
    }

    const auto track = groupFaderTrack (row);
    const int capY = capYFor (track, dbToFaderPos (grp.db));
    g.setColour (meterBg);
    g.fillRoundedRectangle (track.toFloat(), 3.0f);
    g.setColour (blue.withAlpha (0.35f));
    g.fillRoundedRectangle (track.withTop (capY).reduced (1, 0).toFloat(), 2.0f);
    auto cap = Rectangle<float> (26.0f, capHeight).withCentre ({ (float) track.getCentreX(), (float) capY });
    g.setColour (header.brighter (0.15f));
    g.fillRoundedRectangle (cap, 3.0f);
    g.setColour (Colours::black.withAlpha (0.4f));
    g.drawRoundedRectangle (cap, 3.0f, 1.0f);
    g.setColour (Colours::white);
    g.fillRect (cap.withSizeKeepingCentre (20.0f, 2.0f));

    const auto dbr = dbRect (row);
    g.setColour (meterBg);
    g.fillRoundedRectangle (dbr.toFloat(), 3.0f);
    g.setColour (std::abs (grp.db - kGroupFaderRestDb) < 0.05f ? dim : amber);
    g.setFont (FontOptions (11.5f, Font::bold));
    g.drawText (dbText (grp.db) + " dB", dbr, Justification::centred, false);
    g.setColour (off);
    g.setFont (FontOptions (10.0f, Font::bold));
    g.drawText ("VCA", muteRect (row), Justification::centred, false);
}

void MixerView::setGroupFromY (int gi, int y, int row)
{
    if (gi < 0 || gi >= engine.numGroups()) return;
    const float db = faderPosToDb (posForCapY (groupFaderTrack (row), y));
    engine.setGroupDb (gi, db, sofBus, sofMatrix);
    rack.changed();   // member gains changed: save/sync them
    repaint();
    rack.repaint();
}

namespace
{
class GroupBinder : public Component
{
public:
    GroupBinder (Engine& e, int gi, int sof, int cardWidth, int cardHeight, std::function<void()> changed)
        : engine (e), group (gi), sofBus (sof), cardW (cardWidth), cardH (cardHeight), onChanged (std::move (changed))
    {
        addAndMakeVisible (view);
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        for (int r = 0; r < engine.visibleChannels; ++r)
        {
            const int ch = engine.order[(size_t) r];
            auto b = std::make_unique<TextButton> (engine.channel (ch).name);
            b->setClickingTogglesState (true);
            b->setToggleState (engine.groupHas (group, ch), dontSendNotification);
            b->setColour (TextButton::buttonColourId, cardDim);
            b->setColour (TextButton::buttonOnColourId, blue.darker (0.2f));
            b->setColour (TextButton::textColourOffId, text);
            b->setColour (TextButton::textColourOnId, Colours::white);
            b->setTriggeredOnMouseDown (true);
            b->onClick = [this, ch, b = b.get()]
            {
                engine.toggleGroupMember (group, ch, sofBus);
                b->setToggleState (engine.groupHas (group, ch), dontSendNotification);
                if (onChanged) onChanged();
            };
            list.addAndMakeVisible (*b);
            buttons.push_back (std::move (b));
        }
        done.onClick = [this] { if (auto* o = findParentComponentOfClass<Overlay>()) o->close(); };
        done.setTriggeredOnMouseDown (true);
        done.setColour (TextButton::buttonColourId, blue.darker (0.2f));
        addAndMakeVisible (done);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        done.setBounds (r.removeFromBottom (ModalMetrics::buttonHeight).reduced (12, 0)
                         .removeFromRight (fittedButtonWidth (done)));
        view.setBounds (r);
        const int gap = ModalMetrics::gap;
        const int w = jmax (cardW + 8, view.getMaximumVisibleWidth() - 8);
        int widest = 0;
        for (auto& b : buttons)
            widest = jmax (widest, b->getBestWidthForHeight (cardH) + 12);
        const int cw = fixedCardWidth (widest, w);   // one width for every card, six per row at most
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = (int) buttons.size() > 0 ? ((int) buttons.size() + cols - 1) / cols : 0;
        const int contentH = rows > 0 ? rows * (cardH + gap) - gap : 0;
        const int listH = jmax (contentH, view.getMaximumVisibleHeight());
        const int y0 = jmax (0, (listH - contentH) / 2);
        for (int i = 0; i < (int) buttons.size(); ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, (int) buttons.size() - row * cols);
            const int rowW = rowCount * cw + (rowCount - 1) * gap;
            const int x0 = (w - rowW) / 2;
            buttons[(size_t) i]->setBounds (x0 + col * (cw + gap), y0 + row * (cardH + gap), cw, cardH);
        }
        list.setSize (w, listH);
    }
private:
    Engine& engine;
    int group, sofBus, cardW, cardH;
    std::function<void()> onChanged;
    Viewport view;
    Component list;
    std::vector<std::unique_ptr<TextButton>> buttons;
    TextButton done { "Concluir"_t };
};

class MuteGroupBinder : public Component
{
public:
    MuteGroupBinder (Engine& e, int g, std::function<void()> changed) : engine (e), group (g), onChanged (std::move (changed))
    {
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        addAndMakeVisible (view);
        done.setTriggeredOnMouseDown (true);
        done.setColour (TextButton::buttonColourId, blue.darker (0.2f));
        done.onClick = [this] { if (auto* o = findParentComponentOfClass<Overlay>()) o->close(); };
        addAndMakeVisible (done);
        for (int row = 0; row < engine.visibleChannels; ++row)
        {
            const int ch = engine.order[(size_t) row];
            if (engine.isBus (ch) || engine.isAux (ch) || engine.isMaster (ch) || engine.isMatrix (ch)) continue;
            auto b = std::make_unique<TextButton> (engine.channel (ch).name);
            b->setClickingTogglesState (true);
            b->setToggleState (engine.muteGroupHas (group, ch), dontSendNotification);
            b->setColour (TextButton::buttonColourId, cardDim);
            b->setColour (TextButton::buttonOnColourId, blue.darker (0.2f));
            b->setColour (TextButton::textColourOffId, text);
            b->setColour (TextButton::textColourOnId, Colours::white);
            b->setTriggeredOnMouseDown (true);
            b->onClick = [this, ch, button = b.get()]
            {
                engine.toggleMuteGroupMember (group, ch);
                button->setToggleState (engine.muteGroupHas (group, ch), dontSendNotification);
                if (onChanged) onChanged();
            };
            list.addAndMakeVisible (*b);
            buttons.push_back (std::move (b));
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        done.setBounds (r.removeFromBottom (ModalMetrics::buttonHeight).reduced (12, 0)
                         .removeFromRight (fittedButtonWidth (done)));
        view.setBounds (r);
        const int gap = ModalMetrics::gap, cardH = ModalMetrics::cardHeight;
        const int w = jmax (ModalMetrics::cardWidth, view.getMaximumVisibleWidth() - 8);
        int widest = 0;
        for (auto& b : buttons)
            widest = jmax (widest, b->getBestWidthForHeight (cardH) + 12);
        const int cw = fixedCardWidth (widest, w);   // one width for every card, six per row at most
        const int cols = jmax (1, (w + gap) / (cw + gap));
        const int rows = (int) buttons.size() > 0 ? ((int) buttons.size() + cols - 1) / cols : 0;
        const int contentH = rows > 0 ? rows * (cardH + gap) - gap : 0;
        const int listH = jmax (view.getMaximumVisibleHeight(), contentH);
        const int y0 = jmax (0, (listH - contentH) / 2);
        for (int i = 0; i < (int) buttons.size(); ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, (int) buttons.size() - row * cols);
            const int rowW = rowCount * cw + (rowCount - 1) * gap;
            const int x0 = (w - rowW) / 2;
            buttons[(size_t) i]->setBounds (x0 + col * (cw + gap), y0 + row * (cardH + gap), cw, cardH);
        }
        list.setSize (w, listH);
    }

private:
    Engine& engine;
    int group;
    std::function<void()> onChanged;
    Viewport view;
    Component list;
    std::vector<std::unique_ptr<TextButton>> buttons;
    TextButton done { "Concluir"_t };
};

// the mixer strip's fader, scaled down for a dialog: same track, blue fill, grey cap and dB scale
class SendFader : public Component
{
public:
    std::function<void (float)> onChange;
    void setPos (float p) { pos = jlimit (0.0f, 1.0f, p); repaint(); }
    float getPos() const { return pos; }
    static constexpr int capH = 30;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds();
        const auto track = trackRect();
        g.setColour (meterBg);
        g.fillRoundedRectangle (track.toFloat(), 3.0f);
        // the same scale marks as the strip (to the left of the track)
        g.setFont (FontOptions (9.5f));
        for (float dbv : { 12.0f, 6.0f, 0.0f, -5.0f, -10.0f, -20.0f, -30.0f, -40.0f, -60.0f })
        {
            const int y = capYFor (MixerView::dbToFaderPos (dbv));
            g.setColour (dbv == 0.0f ? text : dim);
            g.drawText (dbv > 0 ? "+" + String ((int) dbv) : String ((int) dbv), r.getX(), y - 6, track.getX() - r.getX() - 6,
                        12, Justification::centredRight, false);
            g.setColour (off);
            g.fillRect (track.getX() - 5, y, 4, 1);
        }
        // blue fill below the cap, then the strip's grey cap with its two grip lines
        const int capY = capYFor (pos);
        g.setColour (blue.withAlpha (0.35f));
        g.fillRoundedRectangle (track.withTop (capY).toFloat(), 2.0f);
        auto cap = Rectangle<float> (26.0f, (float) capH).withCentre ({ (float) track.getCentreX(), (float) capY });
        g.setColour (header.brighter (0.15f));
        g.fillRoundedRectangle (cap, 3.0f);
        g.setColour (Colours::black.withAlpha (0.4f));
        g.drawRoundedRectangle (cap, 3.0f, 1.0f);
        g.setColour (Colours::black.withAlpha (0.25f));
        g.fillRect (cap.withSizeKeepingCentre (18.0f, 1.0f).translated (0.0f, -8.0f));
        g.fillRect (cap.withSizeKeepingCentre (18.0f, 1.0f).translated (0.0f, 8.0f));
        g.setColour (Colours::white);
        g.fillRect (cap.withSizeKeepingCentre (20.0f, 2.0f));
    }
    void mouseDown (const MouseEvent& e) override
    {
        // only the cap is a handle; clicking the empty track never jumps the send
        dragging = std::abs (e.y - capYFor (pos)) <= capH / 2 + 6;
    }
    void mouseDrag (const MouseEvent& e) override { if (dragging) setFromY (e.y); }
private:
    bool dragging = false;
    Rectangle<int> trackRect() const
    {
        auto r = getLocalBounds();
        return { r.getCentreX() - 4, r.getY() + 8, 8, jmax (20, r.getHeight() - 16) };
    }
    int capYFor (float p) const
    {
        const auto track = trackRect();
        return track.getBottom() - capH / 2 - roundToInt (jlimit (0.0f, 1.0f, p) * (float) jmax (0, track.getHeight() - capH));
    }
    void setFromY (int y)
    {
        const auto track = trackRect();
        const float p = jlimit (0.0f, 1.0f, ((float) track.getBottom() - (float) capH * 0.5f - (float) y)
                                              / (float) jmax (1, track.getHeight() - capH));
        if (std::abs (p - pos) < 0.0001f) return;
        pos = p;
        repaint();
        if (onChange) onChange (pos);
    }
    float pos = 0.0f;
};

class AuxSendPanel : public Component
{
public:
    AuxSendPanel (Engine& e, int c, int a, std::function<void()> changed)
        : engine (e), ch (c), aux (a), onChanged (std::move (changed))
    {
        const float level = engine.auxSendLevel (ch, aux);
        fader.setPos (MixerView::dbToFaderPos (gainToDb (level)));
        fader.onChange = [this] (float p)
        {
            engine.setAuxSend (ch, aux, dbToGain (MixerView::faderPosToDb (p)));
            updateDb();
            if (onChanged) onChanged();
        };
        addAndMakeVisible (fader);
        db.setJustificationType (Justification::centred);
        db.setFont (FontOptions (ModalMetrics::fontSize, Font::bold));
        db.setColour (Label::textColourId, text);
        addAndMakeVisible (db);
        mute.setClickingTogglesState (false);
        mute.setColour (TextButton::buttonOnColourId, Palette::mute);
        mute.onClick = [this]
        {
            const bool on = ! engine.auxSendMuted (ch, aux);
            engine.setAuxSendMute (ch, aux, on);
            mute.setToggleState (on, dontSendNotification);
            mute.setColour (TextButton::buttonColourId, on ? Palette::mute : card);
            if (onChanged) onChanged();
        };
        tap.setClickingTogglesState (false);
        tap.setColour (TextButton::buttonOnColourId, blue.darker (0.2f));
        tap.onClick = [this]
        {
            const bool pre = ! engine.auxSendPre (ch, aux);
            engine.setAuxSendPre (ch, aux, pre);
            updateTap();
            if (onChanged) onChanged();
        };
        removeBtn.onClick = [this]
        {
            engine.removeAuxSend (ch, aux);
            if (onChanged) onChanged();
            if (auto* o = findParentComponentOfClass<Overlay>()) o->close();
        };
        done.onClick = [this] { if (auto* o = findParentComponentOfClass<Overlay>()) o->close(); };
        for (auto* b : { &mute, &tap, &removeBtn, &done })
        {
            b->setTriggeredOnMouseDown (true);
            addAndMakeVisible (b);
        }
        tap.setColour (TextButton::buttonColourId, card);
        removeBtn.setColour (TextButton::buttonColourId, red.darker (0.25f));
        done.setColour (TextButton::buttonColourId, blue.darker (0.2f));
        updateDb();
        updateTap();
        mute.setToggleState (engine.auxSendMuted (ch, aux), dontSendNotification);
        mute.setColour (TextButton::buttonColourId, engine.auxSendMuted (ch, aux) ? Palette::mute : card);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        auto bottom = r.removeFromBottom (ModalMetrics::buttonHeight);
        done.setBounds (bottom.removeFromRight (fittedButtonWidth (done)));
        bottom.removeFromRight (8);
        removeBtn.setBounds (bottom.removeFromRight (fittedButtonWidth (removeBtn)));
        auto right = r.removeFromRight (160);
        mute.setBounds (right.removeFromTop (ModalMetrics::buttonHeight).removeFromRight (fittedButtonWidth (mute)));
        right.removeFromTop (8);
        tap.setBounds (right.removeFromTop (ModalMetrics::buttonHeight).removeFromRight (fittedButtonWidth (tap)));
        db.setBounds (right.removeFromTop (28));
        fader.setBounds (r);
    }
private:
    void updateDb()
    {
        db.setText (dbText (gainToDb (engine.auxSendLevel (ch, aux))) + " dB", dontSendNotification);
    }
    void updateTap()
    {
        const bool pre = engine.auxSendPre (ch, aux);
        tap.setButtonText (pre ? "PRE" : "POST");
        tap.setToggleState (pre, dontSendNotification);
    }
    Engine& engine;
    int ch, aux;
    std::function<void()> onChanged;
    SendFader fader;
    Label db;
    TextButton mute { "MUTE" }, tap { "POST" }, removeBtn { "Remover envio"_t }, done { "Concluir"_t };
};

// Touch mixer: the colour ribbon opens this grid of every insert, with the same square stills as the desktop rack.
class InsertCard : public Component, private Timer
{
public:
    InsertCard (Engine& e, ThumbStore& t, int c, int s) : engine (e), thumbs (t), ch (c), slot (s) {}

    std::function<void (int)> onOpen, onAdd, onMenu;

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        auto& c = engine.channel (ch);
        auto& s = c.slots[slot];
        if (s.isEmpty())
        {
            g.setColour (cardDim.withAlpha (0.55f));
            g.fillRoundedRectangle (r, 6.0f);
            Path outline;
            outline.addRoundedRectangle (r.reduced (0.5f), 6.0f);
            const float dash[] = { 6.0f, 5.0f };
            PathStrokeType (1.2f).createDashedStroke (outline, outline, dash, 2);
            g.setColour (blue.withAlpha (0.7f));
            g.fillPath (outline);
            g.setColour (blue);
            g.setFont (FontOptions (34.0f));
            g.drawText ("+", getLocalBounds(), Justification::centred, false);
            return;
        }

        const bool on = ! s.bypass;
        const auto rf = r.reduced (0.5f);
        {
            Graphics::ScopedSaveState state (g);
            Path clip;
            clip.addRoundedRectangle (rf, 5.0f);
            g.reduceClipRegion (clip);
            if (const auto img = thumbs.get (s.desc); img.isValid())
                g.drawImage (img, rf, RectanglePlacement::fillDestination);
            else
                g.fillAll (on ? card : cardDim);
            if (! on) g.fillAll (Colours::black.withAlpha (0.55f));
        }
        // the name ribbon, as on the desktop rack cards
        const float ribbonH = jmin (22.0f, r.getHeight() * 0.22f);
        Path ribbon;
        ribbon.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), ribbonH, 5.0f, 5.0f, true, true, false, false);
        g.setColour (Colours::black.withAlpha (0.78f));
        g.fillPath (ribbon);
        if (c.colour >= 0 && c.colour < numChannelColours)
        {
            g.setColour (channelColours[c.colour]);
            g.fillRect (r.reduced (4.0f, 0.0f).withTop (r.getBottom() - 2.0f));
        }
        g.setColour (on ? Colours::white.withAlpha (0.14f) : border);
        g.drawRoundedRectangle (rf, 5.0f, 1.0f);

        auto band = r.withHeight (ribbonH).reduced (7.0f, 0.0f);
        if (s.plugin == nullptr)
        {
            g.setColour (amber);
            g.setFont (FontOptions (10.0f, Font::bold));
            g.drawText ("OFFLINE", band.removeFromRight (jmin (70.0f, band.getWidth() * 0.45f)), Justification::centredRight, false);
        }
        g.setColour (on ? Colours::white : dim);
        g.setFont (FontOptions (jmin (12.5f, ribbonH * 0.58f), Font::bold));
        g.drawFittedText (safeLabel (s.name), band.toNearestInt(), Justification::centredLeft, 1, 0.75f);
    }

    void mouseDown (const MouseEvent&) override
    {
        pressed = true;
        dragged = false;
        downMs = Time::getMillisecondCounterHiRes();
        startTimer (500);
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() > 8) { dragged = true; stopTimer(); }
    }
    void mouseUp (const MouseEvent&) override
    {
        stopTimer();
        if (pressed && ! dragged)
        {
            pressed = false;
            if (const auto& s = engine.channel (ch).slots[slot]; s.isEmpty()) { if (onAdd) onAdd (slot); }
            else if (onOpen) onOpen (slot);
            return;
        }
        pressed = false;
    }
    void timerCallback() override
    {
        stopTimer();
        if (pressed)
        {
            pressed = false;
            if (onMenu) onMenu (slot);
        }
    }

private:
    Engine& engine;
    ThumbStore& thumbs;
    int ch, slot;
    bool pressed = false, dragged = false;
    double downMs = 0.0;
};

class InsertListPanel : public Component
{
public:
    InsertListPanel (Engine& e, int c, ThumbStore& t) : engine (e), ch (c), thumbs (t)
    {
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (false, false, true, true);   // y overflow only; swipes scroll (no x overflow)
        scroller = std::make_unique<TouchScroller> (view);
        addAndMakeVisible (view);
        done.setTriggeredOnMouseDown (true);
        done.setColour (TextButton::buttonColourId, blue.darker (0.2f));
        done.onClick = [this] { if (auto* o = findParentComponentOfClass<Overlay>()) o->close(); };
        addAndMakeVisible (done);
    }

    std::function<void (int)> onOpen, onAdd, onMenu;

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        done.setBounds (r.removeFromBottom (ModalMetrics::buttonHeight).removeFromRight (fittedButtonWidth (done)));
        r.removeFromBottom (8);
        view.setBounds (r);
        rebuild();
    }

private:
    void rebuild()
    {
        const auto& c = engine.channel (ch);
        const int n = c.slots.size();
        if ((int) cards.size() != n)
        {
            cards.clear();
            list.removeAllChildren();
            for (int s = 0; s < n; ++s)
            {
                auto card = std::make_unique<InsertCard> (engine, thumbs, ch, s);
                card->onOpen = [this] (int slot) { if (onOpen) onOpen (slot); };
                card->onAdd  = [this] (int slot) { if (onAdd) onAdd (slot); };
                card->onMenu = [this] (int slot) { if (onMenu) onMenu (slot); };
                list.addAndMakeVisible (*card);
                cards.push_back (std::move (card));
            }
        }
        const int w = jmax (180, view.getWidth() - 8);   // leave room for the vertical scrollbar: no x overflow
        constexpr int cols = 6, gap = 8;
        const int card = jmax (40, (w - (cols - 1) * gap) / cols);
        const int rows = ((int) cards.size() + cols - 1) / cols;
        const int contentH = jmax (0, rows * (card + gap) - gap);
        const int listH = jmax (view.getMaximumVisibleHeight(), contentH);
        const int y0 = jmax (0, (listH - contentH) / 2);
        for (int i = 0; i < (int) cards.size(); ++i)
        {
            const int row = i / cols, col = i % cols;
            const int rowCount = jmin (cols, (int) cards.size() - row * cols);
            const int rowW = rowCount * card + (rowCount - 1) * gap;
            const int rowX = (w - rowW) / 2;
            cards[(size_t) i]->setBounds (rowX + col * (card + gap), y0 + row * (card + gap), card, card);
        }
        list.setSize (w, listH);
    }

    Engine& engine;
    int ch;
    ThumbStore& thumbs;
    Viewport view;
    Component list;
    std::unique_ptr<TouchScroller> scroller;
    std::vector<std::unique_ptr<InsertCard>> cards;
    TextButton done { "Concluir"_t };
};
}

void MixerView::openGroupBinder (int gi)
{
    if (gi < 0 || gi >= engine.numGroups()) return;
    const int h = jmin (760, 120 + engine.visibleChannels * 36);
    Overlay::panel (engine.group (gi).name + "  -  "_t + "Faixas do grupo"_t,
                    std::make_unique<GroupBinder> (engine, gi, sofBus, ModalMetrics::cardWidth, ModalMetrics::cardHeight, [this]
                    {
                        rack.changed();
                        repaint();
                        rack.repaint();
                    }), 620, h);
}

void MixerView::showMuteGroupBinder (int gi)
{
    if (gi < 0 || gi >= engine.numMuteGroups()) return;
    auto* overlay = Overlay::panel ("Grupos de mute  -  "_t + engine.muteGroup (gi).name,
                                    std::make_unique<MuteGroupBinder> (engine, gi, [safe = SafePointer<MixerView> (this)]
                                    {
                                        if (safe == nullptr) return;
                                        safe->rack.changed();
                                        safe->repaint();
                                        safe->rack.repaint();
                                    }), 620, 540);
    juce::ignoreUnused (overlay);
}

void MixerView::startRename (int row)
{
    if (row < 0 || row >= rowCount()) return;
    if (touchUi())   // no keyboard: the same name list as the rack
    {
        if (const int g = groupAt (row); g >= 0)
        {
            SafePointer<MixerView> safe (this);
            rack.askName ("Renomear grupo"_t, engine.group (g).name, [safe, g] (String name)
            {
                if (safe == nullptr || name.isEmpty() || g >= safe->engine.numGroups()) return;
                safe->engine.group (g).name = name;
                safe->rack.changed();
                safe->repaint();
            });
        }
        else if (const int ch = channelAt (row); ch >= 0)
        {
            SafePointer<MixerView> safe (this);
            rack.askName ("Renomear canal"_t, engine.channel (ch).name, [safe, ch] (String name)
            {
                if (safe == nullptr || name.isEmpty() || ch >= safe->engine.numChannels()) return;
                safe->engine.channel (ch).name = name;
                safe->rack.changed();
                safe->repaint();
            });
        }
        return;
    }
    finishRename (true);
    renamingRow = row;
    renamingCh = -1;
    renamingGroup = -1;
    if (const int g = groupAt (row); g >= 0)
        renamingGroup = g;
    else
        renamingCh = channelAt (row);
    if (renamingGroup < 0 && renamingCh < 0) { renamingRow = -1; return; }
    // tabbing to the next strip: scroll it into view when it is past the mixer's right edge
    if (auto* vp = findParentComponentOfClass<Viewport>())
    {
        const auto strip = stripRect (row);
        const int visible = vp->getMaximumVisibleWidth();
        int x = vp->getViewPositionX();
        if (strip.getX() < x) x = strip.getX();
        else if (strip.getRight() > x + visible) x = strip.getRight() - visible;
        x = jlimit (0, jmax (0, getWidth() - visible), x);
        if (x != vp->getViewPositionX())
            vp->setViewPosition (x, vp->getViewPositionY());
    }
    auto r = stripRect (row).reduced (5, 0);
    nameEditor.setBounds (Rectangle<int> (r.getX(), r.getY() + 23, r.getWidth(), 21).expanded (1, 1));
    nameEditor.setFont (FontOptions (12.5f, Font::bold));
    nameEditor.setText (renamingGroup >= 0 ? engine.group (renamingGroup).name : engine.channel (renamingCh).name, false);
    nameEditor.setVisible (true);
    nameEditor.grabKeyboardFocus();
    nameEditor.selectAll();
    repaint (stripRect (row));
}

void MixerView::finishRename (bool commit)
{
    if (renamingRow < 0) return;
    const int row = renamingRow, ch = renamingCh, g = renamingGroup;
    renamingRow = renamingCh = renamingGroup = -1;   // hiding the editor must not re-enter here
    const auto name = nameEditor.getText().trim();
    if (commit && name.isNotEmpty())
    {
        if (g >= 0 && g < engine.numGroups()) engine.group (g).name = name;
        else if (ch >= 0 && ch < engine.numChannels()) engine.channel (ch).name = name;
    }
    nameEditor.setVisible (false);
    rack.changed();
    repaint (stripRect (row));
}

void MixerView::showAuxSendModal (int ch, int aux)
{
    if (ch < 0 || ch >= engine.numChannels() || aux < 0 || aux >= engine.numAux()) return;
    SafePointer<MixerView> safe (this);
    const auto title = (engine.auxChannel (aux) >= 0 ? engine.channel (engine.auxChannel (aux)).name : "Aux " + String (aux + 1))
                       + "  -  "_t + engine.channel (ch).name;
    Overlay::panel (title, std::make_unique<AuxSendPanel> (engine, ch, aux, [safe]
    {
        if (safe == nullptr) return;
        safe->rack.changed();
        safe->repaint();
    }), 430, 340);
}

void MixerView::showAuxSendMenu (int ch, int aux)
{
    SafePointer<MixerView> safe (this);
    PopupMenu m;
    m.addItem (1, "Editar envio..."_t);
    m.addItem (2, "Remover envio"_t);
    m.showMenuAsync (RackView::menuOptions(), [safe, ch, aux] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 1) safe->showAuxSendModal (ch, aux);
        else if (r == 2)
        {
            safe->engine.removeAuxSend (ch, aux);
            safe->rack.changed();
            safe->repaint();
        }
    });
}

// Touch channel screen: Config + one tab per insert (each tab shows the insert's still), the chosen
// insert's screen below. Tabs are the size of the touch insert cards.
class ChannelTabsPanel : public Component
{
public:
    ChannelTabsPanel (Engine& e, int c, ThumbStore& t, int selectSlot = -1)
        : engine (e), ch (c), thumbs (t), selected (selectSlot)
    {
    }
    std::function<void (int)> onOpen, onAdd, onMenu;
    std::function<void()> onSend, onMoved;
    std::function<void (int)> onSendEdit;
    void refresh() { resized(); repaint(); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (2);
        auto& c = engine.channel (ch);
        const int n = 1 + (int) c.slots.size() + (int) sendSlots().size();   // Config + inserts + aux sends
        const int gap = 6;
        tabH = jlimit (48, 140, (r.getWidth() - 5 * 8) / 6);
        tabW = jmax (40, jmin (tabH, (r.getWidth() - (n - 1) * gap) / jmax (1, n)));
        tabH = jmin (tabH, tabW);
        tabs.clear();
        int x = r.getX();
        for (int i = 0; i < n; ++i)
        {
            tabs.push_back ({ x, r.getY(), tabW, tabH });
            x += tabW + gap;
        }
    }
    void paint (Graphics& g) override
    {
        g.fillAll (bar);   // opaque, so no stale pixels from behind show in the band below the tabs
        auto& c = engine.channel (ch);
        for (int i = 0; i < (int) tabs.size(); ++i)
        {
            const bool on = i == selected + 1;
            const auto r = tabs[(size_t) i].toFloat();
            g.setColour (on ? blue.darker (0.25f) : cardDim);
            g.fillRoundedRectangle (r, 6.0f);
            g.setColour (on ? blue : border);
            g.drawRoundedRectangle (r, 6.0f, 1.0f);
            if (i == 0)
            {
                g.setColour (text);
                g.setFont (FontOptions (jmin (14.0f, tabH * 0.24f), Font::bold));
                g.drawText ("Config", tabs[0], Justification::centred, false);
                continue;
            }
            const int slotCount = (int) c.slots.size();
            const int slot = i - 1;
            if (slot < slotCount)
            {
                auto& s = c.slots[slot];
                {
                    Graphics::ScopedSaveState state (g);
                    Path clip;
                    clip.addRoundedRectangle (r.reduced (1.0f), 5.0f);
                    g.reduceClipRegion (clip);
                    if (const auto img = thumbs.get (s.desc); img.isValid())
                        g.drawImage (img, r.reduced (1.0f), RectanglePlacement::fillDestination);
                    else
                    {
                        g.setColour (s.isEmpty() ? cardDim.withAlpha (0.5f) : card);
                        g.fillRect (r.reduced (1.0f));
                    }
                }
                g.setColour (Colours::black.withAlpha (0.72f));
                const int bandH = jmax (16, (int) (tabH * 0.3f));
                const auto band = tabs[(size_t) i].withTrimmedTop (tabs[(size_t) i].getHeight() - bandH);
                Path bandPath;
                bandPath.addRoundedRectangle ((float) band.getX(), (float) band.getY(), (float) band.getWidth(),
                                              (float) band.getHeight(), 5.0f, 5.0f, false, false, true, true);
                g.fillPath (bandPath);
                g.setColour (text);
                g.setFont (FontOptions (jmin (11.0f, bandH * 0.7f), Font::bold));
                const auto tabName = safeLabel (s.name);
                g.drawFittedText (s.isEmpty() ? "+" : (tabName.isEmpty() ? "?" : tabName), tabs[(size_t) i].withTrimmedTop (tabs[(size_t) i].getHeight() - bandH).reduced (4, 0),
                                  Justification::centred, 1, 0.7f);
                if (draggingTab && slot == dragFrom)
                {
                    g.setColour (Colours::black.withAlpha (0.35f));
                    g.fillRoundedRectangle (r, 6.0f);   // the tab being dragged
                }
                if (draggingTab && slot == dragTo && dragTo != dragFrom)
                {
                    g.setColour (blue);
                    g.drawRoundedRectangle (r.reduced (1.0f), 6.0f, 2.5f);   // where it will land
                }
            }
            else
            {
                const auto sends = sendSlots();
                const int si = slot - slotCount;
                if (si < 0 || si >= (int) sends.size()) continue;
                const int aux = sends[(size_t) si];
                const int ac = engine.auxChannel (aux);
                const auto auxName = ac >= 0 ? engine.channel (ac).name : "Aux " + String (aux + 1);
                g.setColour (card);
                g.fillRect (r.reduced (1.0f));
                g.setColour (blue.withAlpha (0.75f));
                g.fillRoundedRectangle (r.reduced (1.0f).removeFromTop (5.0f), 2.0f);
                const int bandH = jmax (16, (int) (tabH * 0.3f));
                const auto band = tabs[(size_t) i].withTrimmedTop (tabs[(size_t) i].getHeight() - bandH);
                Path bandPath;
                bandPath.addRoundedRectangle ((float) band.getX(), (float) band.getY(), (float) band.getWidth(),
                                              (float) band.getHeight(), 5.0f, 5.0f, false, false, true, true);
                g.setColour (Colours::black.withAlpha (0.72f));
                g.fillPath (bandPath);
                g.setColour (text);
                g.setFont (FontOptions (jmin (10.0f, bandH * 0.62f), Font::bold));
                g.drawFittedText ("A" + String (aux + 1) + " " + safeLabel (auxName), band.reduced (4, 0),
                                  Justification::centred, 1, 0.7f);
            }
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        draggingTab = false;
        dragFrom = dragTo = -1;
        for (int i = 0; i < (int) tabs.size(); ++i)
            if (tabs[(size_t) i].contains (e.getPosition()))
            {
                selected = i - 1;
                auto& c = engine.channel (ch);
                if (selected >= 0 && selected < (int) c.slots.size())
                {
                    if (c.slots[selected].isEmpty())
                    {
                        if (onAdd) onAdd (selected);
                    }
                    else
                    {
                        dragFrom = dragTo = selected;   // an insert tab can be dragged to a new position
                        if (onOpen) onOpen (selected);   // the plugin opens in its own centred modal above this one
                    }
                }
                else
                {
                    const auto sends = sendSlots();
                    const int si = selected - (int) c.slots.size();
                    if (si >= 0 && si < (int) sends.size() && onSendEdit != nullptr)
                        onSendEdit (sends[(size_t) si]);
                }
                repaint();
                return;
            }
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragFrom < 0) return;
        if (! draggingTab)
        {
            if (e.getDistanceFromDragStart() < 10) return;   // a tap, not a drag
            draggingTab = true;
        }
        const int used = (int) engine.channel (ch).slots.size();
        dragTo = jlimit (0, jmax (0, used - 1), tabIndexAt (e.getPosition()) - 1);
        repaint();
    }
    void mouseUp (const MouseEvent&) override
    {
        if (draggingTab && dragFrom >= 0 && dragTo >= 0 && dragTo != dragFrom)
        {
            engine.movePlugin (ch, dragFrom, ch, dragTo);
            selected = dragTo;
            if (onMoved) onMoved();
        }
        draggingTab = false;
        dragFrom = dragTo = -1;
        repaint();
    }
private:
    std::vector<int> sendSlots() const
    {
        std::vector<int> v;
        for (int a = 0; a < engine.numAux(); ++a)
            if (engine.hasAuxSend (ch, a)) v.push_back (a);
        return v;
    }
    int tabIndexAt (Point<int> p) const
    {
        if (tabs.empty()) return -1;
        if (p.x < tabs.front().getX()) return 0;
        for (int i = 0; i < (int) tabs.size(); ++i)
            if (p.x < tabs[(size_t) i].getRight()) return i;
        return (int) tabs.size() - 1;
    }
    Engine& engine;
    int ch;
    ThumbStore& thumbs;
    std::vector<Rectangle<int>> tabs;
    int selected = -1, tabH = 64, tabW = 64;
    bool draggingTab = false;
    int dragFrom = -1, dragTo = -1;
};

void MixerView::showInsertList (int ch, int selectSlot)
{
    if (ch < 0 || ch >= engine.numChannels()) return;
    if (insertOverlay != nullptr)
        if (auto* old = dynamic_cast<Overlay*> (insertOverlay.getComponent())) old->close();
    for (int s = 0; s < (int) engine.channel (ch).slots.size(); ++s)
        rack.closeEditor (ch, s);   // the modal opens the selected editor in its own window above
    auto panel = std::make_unique<ChannelTabsPanel> (engine, ch, thumbs, selectSlot);
    auto* raw = panel.get();
    const auto* top = getTopLevelComponent();
    const int modalW = top != nullptr ? jlimit (640, 1600, roundToInt ((float) top->getWidth() * 0.6f)) : 900;
    int sends = 0;
    for (int a = 0; a < engine.numAux(); ++a)
        if (engine.hasAuxSend (ch, a)) ++sends;
    const int nTabs = 1 + (int) engine.channel (ch).slots.size() + sends;
    const int contentW = modalW - 48;
    int tabH = jlimit (48, 140, (contentW - 40) / 6);
    const int tabW = jmax (40, jmin (tabH, (contentW - (nTabs - 1) * 6) / jmax (1, nTabs)));
    tabH = jmin (tabH, tabW);
    const int modalH = jlimit (120, 300, tabH + 40);   // tabs + compact title; no preview/footer below
    auto* o = Overlay::panel ("Inserts  -  "_t + engine.channel (ch).name, std::move (panel), modalW, modalH);
    if (o == nullptr) return;
    insertOverlay = o;
    o->setTabsChrome();
    o->setGlueTop();
    o->setPanelOnlyHits();   // clicks outside reach the rack; another insert replaces this modal
    SafePointer<MixerView> safe (this);
    SafePointer<Overlay> overlay (o);
    raw->onOpen = [safe, ch, overlay] (int s)
    {
        if (safe != nullptr)
            safe->rack.openEditor (ch, s, overlay != nullptr ? overlay->panelBounds().getBottom() + 6 : -1);
    };
    raw->onMenu = [safe, overlay, ch] (int s)
    {
        if (overlay != nullptr) overlay->close();
        if (safe != nullptr)
        {
            safe->rack.onEditorCancelled = nullptr;
            safe->rack.closeAllEditors();
            safe->rack.showSlotMenu (ch, s);
        }
    };
    raw->onAdd = [safe, overlay, ch] (int s)
    {
        if (overlay != nullptr) overlay->close();
        if (safe == nullptr) return;
        safe->rack.onEditorCancelled = nullptr;
        safe->rack.closeAllEditors();
        // choose a plugin first, then come back to this channel screen with the new insert selected
        safe->rack.showPicker (ch, s, [safe, ch, s]
        {
            if (safe != nullptr) safe->showInsertList (ch, s);
        });
    };
    o->onCancel = [safe, overlay]
    {
        if (safe != nullptr)
        {
            safe->rack.onEditorCancelled = nullptr;
            safe->rack.closeAllEditors();
        }
        if (overlay != nullptr) overlay->close();
    };
    if (safe != nullptr)
        safe->rack.onEditorCancelled = [safe, overlay]
        {
            if (safe != nullptr) safe->rack.onEditorCancelled = nullptr;
            if (overlay != nullptr) overlay->close();   // X on the plugin closes the tab modal too
        };
    raw->onSend = [safe, ch, panel = SafePointer<ChannelTabsPanel> (raw)]
    {
        if (safe == nullptr) return;
        safe->rack.showSendMenu (ch, [panel]
        {
            if (panel != nullptr) panel->refresh();
        });
    };
    raw->onSendEdit = [safe, ch] (int aux)
    {
        if (safe != nullptr) safe->showAuxSendModal (ch, aux);
    };
    raw->onMoved = [safe]
    {
        if (safe == nullptr) return;
        safe->rack.changed();   // the strip behind the modal shows the new insert order
        safe->repaint();
    };
    // the tab screen is a preview; the plugin itself opens in its own centred modal above, at its own UI size
    if (selectSlot >= 0 && selectSlot < (int) engine.channel (ch).slots.size()
        && ! engine.channel (ch).slots[selectSlot].isEmpty())
        rack.openEditor (ch, selectSlot, overlay != nullptr ? overlay->panelBounds().getBottom() + 6 : -1);
}

void MixerView::paintPill (Graphics& g, int row, int s)
{
    auto& c = engine.channel (channelAt (row));
    auto& slot = c.slots[s];
    const auto r = pillRect (row, s);
    const auto rf = r.toFloat();
    const float radius = pillRadius (rf);
    if (touchUi())   // Android/touch mixer: labels only, one row per insert (no stills)
    {
        if (slot.isEmpty())
        {
            g.setColour (cardDim);
            g.fillRoundedRectangle (rf, 3.0f);
            g.setColour (off);
            g.drawRoundedRectangle (rf.reduced (0.5f), 3.0f, 1.0f);
            g.setFont (FontOptions (10.0f, Font::bold));
            g.drawText ("+", r, Justification::centred, false);
            return;
        }
        const bool on = ! slot.bypass;
        g.setColour (on ? header : cardDim);
        g.fillRoundedRectangle (rf, 3.0f);
        g.setColour (on ? Colours::white.withAlpha (0.14f) : border);
        g.drawRoundedRectangle (rf.reduced (0.5f), 3.0f, 1.0f);
        g.setColour (slot.plugin == nullptr ? amber : on ? text : dim);
        g.setFont (FontOptions (10.0f, Font::bold));
        g.drawFittedText (safeLabel (slot.name), r.reduced (6, 0), Justification::centred, 1, 0.75f);
        return;
    }
    const bool tall = rf.getHeight() >= 34.0f;
    if (slot.isEmpty())
    {
        g.setColour (cardDim.withAlpha (0.6f));
        g.fillRoundedRectangle (rf, radius);
        g.setColour (off.withAlpha (0.6f));
        g.drawRoundedRectangle (rf.reduced (0.5f), radius, 1.0f);
        g.setColour (off);
        g.setFont (FontOptions (tall ? 16.0f : 13.0f));
        g.drawText ("+", r, Justification::centred, false);
        return;
    }
    const bool on = ! slot.bypass;
    {
        // same look as the rack cards: the plugin's still under a dark veil
        Graphics::ScopedSaveState state (g);
        Path clipPath;
        clipPath.addRoundedRectangle (rf, radius);
        g.reduceClipRegion (clipPath);
        if (auto img = thumbs.get (slot.desc); img.isValid())
        {
            g.drawImage (img, rf, RectanglePlacement::fillDestination);   // at full brightness
            if (! on) g.fillAll (Colours::black.withAlpha (0.55f));
            // a dark band behind the dot and name: the whole pill when it's short, a ribbon on top when tall
            g.setColour (Colours::black.withAlpha (0.75f));
            g.fillRect (tall ? rf.withHeight (18.0f) : rf);
        }
        else
            g.fillAll (on ? header : cardDim);
        if (c.colour >= 0 && c.colour < numChannelColours)
        {
            g.setColour (channelColours[c.colour]);
            g.fillRect (rf.withTop (rf.getBottom() - 2.0f));
        }
    }
    g.setColour (on ? Colours::white.withAlpha (0.14f) : border);
    g.drawRoundedRectangle (rf.reduced (0.5f), radius, 1.0f);

    // (no power dot any more: Ctrl+click bypasses the insert, Alt+click removes it)

    g.setColour (on ? Colours::white : dim);
    if (tall)
    {
        g.setFont (FontOptions (10.5f, Font::bold));
        g.drawText (slot.name, r.withHeight (18).withTrimmedLeft (6).withTrimmedRight (4), Justification::centredLeft, true);   // in the ribbon, the dot's room now the label's
    }
    else
    {
        g.setFont (FontOptions (11.0f, Font::bold));
        g.drawFittedText (safeLabel (slot.name), r.withTrimmedLeft (6).withTrimmedRight (6), Justification::centredLeft, 1, 1.0f);
    }
    if (slot.plugin == nullptr)   // kept from the session, can't be loaded here
    {
        g.setColour (amber);
        g.setFont (FontOptions (9.5f, Font::bold));
        g.drawText ("OFFLINE", r.reduced (8, 3).removeFromBottom (13), Justification::centredRight, false);
    }
}

void MixerView::paintAuxPill (Graphics& g, int row, int aux)
{
    const int ch = channelAt (row);
    if (ch < 0 || aux < 0 || aux >= engine.numAux()) return;
    const auto sends = auxSendSlots (ch);
    int index = -1;
    for (int i = 0; i < (int) sends.size(); ++i)
        if (sends[(size_t) i] == aux) { index = i; break; }
    if (index < 0) return;
    const auto r = pillRect (row, engine.channel (ch).slots.size() + index);
    const auto rf = r.toFloat();
    const bool muted = engine.auxSendMuted (ch, aux);
    if (touchUi())   // labels only, the same single row as the inserts
    {
        g.setColour (muted ? cardDim.withAlpha (0.55f) : cardDim);
        g.fillRoundedRectangle (rf, 3.0f);
        g.setColour (muted ? off : blue.withAlpha (0.65f));
        g.drawRoundedRectangle (rf.reduced (0.5f), 3.0f, 1.0f);
        g.setColour (muted ? dim : text);
        g.setFont (FontOptions (10.0f, Font::bold));
        String t = "A" + String (aux + 1) + "  " + (engine.auxSendPre (ch, aux) ? "PRE " : "POST ");
        t << dbText (gainToDb (engine.auxSendLevel (ch, aux))) << " dB";
        g.drawFittedText (safeLabel (t), r.reduced (6, 0), Justification::centred, 1, 0.7f);
        return;
    }
    const float radius = pillRadius (rf);
    g.setColour (muted ? cardDim.withAlpha (0.55f) : cardDim);
    g.fillRoundedRectangle (rf, radius);
    g.setColour (muted ? off : blue.withAlpha (0.65f));
    g.drawRoundedRectangle (rf.reduced (0.5f), radius, 1.0f);
    g.setColour (muted ? dim : text);
    g.setFont (FontOptions (11.0f, Font::bold));
    const int auxCh = engine.auxChannel (aux);
    g.drawFittedText (safeLabel (auxCh >= 0 ? engine.channel (auxCh).name : "Aux " + String (aux + 1)),
                      r.withTrimmedLeft (6).withTrimmedRight (6).withTrimmedBottom (12), Justification::centredLeft, 1, 0.8f);
    g.setFont (FontOptions (9.5f, Font::bold));
    g.setColour (muted ? off : (engine.auxSendPre (ch, aux) ? amber : dim));
    String sendText = engine.auxSendPre (ch, aux) ? "PRE " : "POST ";
    sendText << dbText (gainToDb (engine.auxSendLevel (ch, aux))) << " dB";
    g.drawText (sendText, r.reduced (7, 2).removeFromBottom (12), Justification::centredRight, false);
}

void MixerView::paintMeter (Graphics& g, int row)
{
    const int ch = channelAt (row);
    const auto m = meterRect (row);
    const bool st = engine.channel (ch).stereo || engine.channel (ch).dualOut;
    const int w = st ? (m.getWidth() - 3) / 2 : m.getWidth();
    auto bar1 = m.withWidth (w), bar2 = m.withTrimmedLeft (w + 3);
    g.setColour (meterBg);
    g.fillRect (bar1);
    if (st) g.fillRect (bar2);
    // 0 dBFS mark
    const int zeroY = m.getBottom() - roundToInt (meterNormMixer (1.0f) * (float) m.getHeight());
    auto level = [&] (Rectangle<int> b, float peak)
    {
        const int h = roundToInt (meterNormMixer (peak) * (float) b.getHeight());
        const auto lit = b.withTop (b.getBottom() - h);
        g.setColour (meterOut);
        g.fillRect (lit.withTop (jmax (lit.getY(), zeroY + 1)));
        if (lit.getY() <= zeroY)
        {
            g.setColour (clip);
            g.fillRect (lit.withBottom (zeroY + 1));
        }
    };
    level (bar1, st ? meterL[ch] : jmax (meterL[ch], meterR[ch]));
    if (st) level (bar2, meterR[ch]);
    g.setColour (dim.withAlpha (0.5f));
    g.fillRect (m.getX(), zeroY, m.getWidth(), 1);
}

//==============================================================================
void MixerView::tickMeters (Rectangle<int> view)
{
    fitChannelState();
    auto tickRow = [this] (int row)
    {
        if (groupAt (row) >= 0)
            return;   // a group has no meter
        const int ch = channelAt (row);
        auto& c = engine.channel (ch);
        // post-fader: the plugins' output times the fader
        const float g = (c.mute || c.muteGroupActive.load (std::memory_order_relaxed)) ? 0.0f : c.gain.load();
        const float pl = c.outPeakL.exchange (0.0f) * g, pr = c.outPeakR.exchange (0.0f) * g;
        const float nl = jmax (pl, meterL[ch] * 0.82f), nr = jmax (pr, meterR[ch] * 0.82f);
        const bool moved = std::abs (meterNormMixer (nl) - meterNormMixer (meterL[ch])) > 0.004f
                        || std::abs (meterNormMixer (nr) - meterNormMixer (meterR[ch])) > 0.004f;
        meterL[ch] = nl < 0.0005f ? 0.0f : nl;
        meterR[ch] = nr < 0.0005f ? 0.0f : nr;
        if (moved)
            repaint (meterRect (row));
        if (c.muteGroupActive.load (std::memory_order_relaxed))
            repaint (muteRect (row));
    };
    const int first = jmax (0, (view.getX() - PAD) / (STRIP_W + GAP));
    const int last = jmin (rowCount() - 1, (view.getRight() - PAD) / (STRIP_W + GAP));
    for (int row = first; row <= last; ++row)
        tickRow (row);
    if (const int pinned = rowCount() - 1; pinned > last && pinned >= 0)
        tickRow (pinned);   // the pinned master
}

MixerView::Hit MixerView::hitTest (Point<int> p) const
{
    Hit h;
    if (p.x < PAD)
        return h;
    int row = (p.x - PAD) / (STRIP_W + GAP);
    const int lastRow = rowCount() - 1;
    if (lastRow >= 0 && stripRect (lastRow).contains (p))
        row = lastRow;   // the pinned master wins over whatever scrolls under it
    else if (row > lastRow || ! stripRect (row).contains (p))
        return h;
    h.row = row;
    if (const int g = groupAt (row); g >= 0)
    {
        h.group = g;
        if (groupMemberArea (row).contains (p) && groupPlusRect (row).contains (p))
        {
            h.part = Part::pill;
            h.slot = -2;   // the + that opens the binder, after the last track
            return h;
        }
        const auto& grp = engine.group (g);
        if (groupMemberArea (row).contains (p))
        {
            for (int i = 0; i < (int) grp.members.size(); ++i)
                if (groupCardRect (row, i).contains (p))
                {
                    h.part = Part::pill;
                    h.slot = i;
                    return h;
                }
        }
        if (faderArea (row).contains (p) || dbRect (row).contains (p)) h.part = Part::fader;
        else h.part = Part::head;
        return h;
    }
    h.ch = channelAt (row);
    if (tabRect (row).contains (p)) { h.part = Part::tab; return h; }
    const auto sends = auxSendSlots (h.ch);
    const int slots = engine.channel (h.ch).slots.size(), total = slots + (int) sends.size();
    for (int s = 0; s < total && pillsArea (row).contains (p); ++s)
        if (pillRect (row, s).contains (p))
        {
            if (s < slots) h.slot = s;
            else h.aux = sends[(size_t) (s - slots)];
            h.part = Part::pill;   // no power button: Ctrl+click bypasses, Alt+click removes
            return h;
        }
    if (touchStripLayout (row) && sourceRect (row).expanded (2, 2).contains (p))
    {
        // the top label is the input/output source; tapping it opens that channel's I/O sets
        const int ch = channelAt (row);
        h.part = (engine.isBus (ch) || engine.isAux (ch) || engine.isMatrix (ch)) ? Part::out : Part::in;
        return h;
    }
    if (canPafl (row) && (! touchStripLayout (row) || ! hasTap (row)) && paflRect (row).expanded (2, 2).contains (p))
    {
        h.part = Part::pafl;   // placeholder for now
        return h;
    }
    if (muteKeyRect (row).contains (p)) h.part = Part::mute;
    else if (hasIO (row) && inRect (row).expanded (2, 4).contains (p)) h.part = Part::in;
    else if (hasIO (row) && outTrackRect (row).expanded (2, 4).contains (p)) h.part = Part::out;
    else if (hasOut (row) && outRect (row).expanded (2, 4).contains (p)) h.part = Part::out;
    else if (hasTap (row) && tapRect (row).expanded (4, 4).contains (p)) h.part = Part::tap;
    else if (hasPan (row) && panRect (row).expanded (6, 8).contains (p)) h.part = Part::pan;
    else if (faderArea (row).contains (p) || dbRect (row).contains (p)) h.part = Part::fader;
    else h.part = Part::head;
    return h;
}

bool MixerView::dragStartsOnControl (Point<int> p) const
{
    const auto h = hitTest (p);
    return h.part == Part::fader || h.part == Part::pan || h.part == Part::mute
           || h.part == Part::tap || h.part == Part::in || h.part == Part::out || h.part == Part::pafl;
}

void MixerView::setGain (const std::vector<int>& chans, float db)
{
    for (int t : chans)
        setFaderValue (t, dbToGain (db));
    repaintChannels (chans);
}

void MixerView::showBusMenu (int ch)
{
    ++pressToken;
    pressed = {};
    auto& c = engine.channel (ch);
    PopupMenu m;
    m.addItem (1, "Estéreo"_t, true, c.stereo);
    m.addItem (2, "Sem saída"_t, true, c.outL < 0 && c.outR < 0);
    m.addItem (3, "Cor..."_t);
    if (auto* d = engine.deviceManager.getCurrentAudioDevice())
    {
        const auto names = d->getOutputChannelNames();
        const auto active = d->getActiveOutputChannels();
        const int n = jmin (names.size(), kMaxDeviceChannels);
        PopupMenu outs;
        bool any = false;
        if (c.stereo)
        {
            for (int i = 0; i + 1 < n; ++i)
                if (active[i] && active[i + 1]) { outs.addItem (100 + i, names[i] + " / " + names[i + 1]); any = true; }
        }
        else
        {
            for (int i = 0; i < n; ++i)
                if (active[i]) { outs.addItem (100 + i, names[i]); any = true; }
        }
        m.addSubMenu ("Saída"_t, outs, any);
    }
    SafePointer<MixerView> safe (this);
    m.showMenuAsync (RackView::menuOptions(), [safe, ch] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& c = safe->engine.channel (ch);
        if (r == 1)
        {
            c.stereo = ! c.stereo;
            if (! c.stereo) c.outR = -1;
        }
        else if (r == 2)
            c.outL = c.outR = -1;
        else if (r == 3)
            safe->rack.showColours (ch);
        else if (r >= 100)
        {
            const int i = r - 100;
            c.outL = i;
            c.outR = c.stereo ? i + 1 : -1;
        }
        safe->rack.changed();
        safe->repaint();
        safe->rack.repaint();
    });
}

void MixerView::mouseDown (const MouseEvent& e)
{
    if (nameEditor.isVisible() && ! nameEditor.getBounds().contains (e.getPosition()))
        finishRename (true);   // a click anywhere else commits the name
    pressed = hitTest (e.getPosition());
    draggingView = false;
    const auto h = pressed;
    blockedTouchScroll() = h.part == Part::fader || h.part == Part::pan || h.part == Part::mute
                           || h.part == Part::tap || h.part == Part::in || h.part == Part::out
                           || h.part == Part::pafl;
    if (h.part == Part::none)
    {
        rack.clearSelection();   // clicking the empty mixer background drops the selected strips
        pressed = {};
        return;
    }
    if (e.getNumberOfClicks() >= 2)
    {
        // act on the second press itself, then swallow the framework's own double-click that follows
        doubleClickHandled = false;
        mouseDoubleClick (e);
        doubleClickHandled = true;
        pressed = {};
        return;
    }
    if (h.part == Part::add)
    {
        engine.addTrack();
        rack.updateSize();
        rack.changed();
        pressed = {};
        return;
    }
    if (h.group >= 0)
    {
        if (e.mods.isPopupMenu())
        {
            ++pressToken;
            const int group = h.group;
            SafePointer<MixerView> safe (this);
            PopupMenu m;
            m.addItem (1, "Cor..."_t);
            m.addItem (2, "Renomear..."_t);
            m.showMenuAsync (RackView::menuOptions(), [safe, group] (int r)
            {
                if (safe == nullptr || r == 0) return;
                if (r == 1) safe->rack.showGroupColours (group);
                else if (r == 2)
                    for (int i = 0; i < safe->rowCount(); ++i)
                        if (safe->groupAt (i) == group) { safe->startRename (i); break; }
            });
            pressed = {};
            return;
        }
        if (h.part == Part::fader)
        {
            // only the cap is a handle: pressing the empty track must never move the lever
            const auto track = groupFaderTrack (h.row);
            const int capY = capYFor (track, dbToFaderPos (engine.group (h.group).db));
            if (scrollGestureActive() || std::abs (e.y - capY) > roundToInt (capHeight * 0.5f)) { pressed = {}; return; }
            groupDragDownY = e.y;
        }
        else if (h.part == Part::pill)
        {
            if (h.slot == -2)   // the +
                openGroupBinder (h.group);
            else   // a bound track: clicking it takes the track out of the group
            {
                const auto& members = engine.group (h.group).members;
                if (h.slot >= 0 && h.slot < (int) members.size())
                {
                    engine.toggleGroupMember (h.group, members[(size_t) h.slot], sofBus);
                    rack.changed();
                    repaint();
                    rack.repaint();
                }
            }
            pressed = {};
        }
        return;
    }
    auto& c = engine.channel (h.ch);
    if (e.mods.isPopupMenu())
    {
        if (h.aux >= 0)
        {
            showAuxSendMenu (h.ch, h.aux);
            pressed = {};
            return;
        }
        if (h.slot >= 0)
        {
            if (c.slots[h.slot].isEmpty()) rack.showInsertAddMenu (h.ch, h.slot);
            else rack.showSlotMenu (h.ch, h.slot);
            pressed = {};
            return;
        }
        if (c.isBus || engine.isAux (h.ch) || c.isMatrix) showBusMenu (h.ch);
        else rack.showChannelMenu (h.ch);
        pressed = {};
        return;
    }
    if (touchUi() && (c.isBus || engine.isAux (h.ch) || c.isMatrix))
    {
        const int token = ++pressToken;
        SafePointer<MixerView> safe (this);
        Timer::callAfterDelay (500, [safe, token]
        {
            if (safe == nullptr || safe->pressToken != token) return;
            if (safe->pressed.ch >= 0) safe->showBusMenu (safe->pressed.ch);
        });
    }
    // Ctrl on a pill: bypass it. Alt-click removes it; Alt-drag copies it.
    if (e.mods.isCommandDown() && h.part == Part::pill && h.aux < 0 && h.slot >= 0 && ! c.slots[h.slot].isEmpty())
    {
        rack.setBypass (h.ch, h.slot, ! c.slots[h.slot].bypass);
        pressed = {};
        return;
    }

    switch (h.part)
    {
        case Part::head:
            rack.selectMixerChannel (h.ch, e.mods);   // tracks, buses, aux and master all selectable here
            break;
        case Part::tab:
            rack.selectMixerChannel (h.ch, e.mods);
            if (touchUi()) showInsertList (h.ch);   // the colour ribbon also opens every insert
            break;
        case Part::pill:
            pillDragStart = pillScroll (h.ch);   // a drag up/down scrolls the pills
            break;
        case Part::mute:
            rack.setMute (h.ch, ! c.mute);                             // repaints that strip
            break;
        case Part::pafl:
            engine.setPafl (h.ch, ! engine.isPafl (h.ch));
            repaintChannels ({ h.ch });
            break;
        case Part::pan:
            // only the cap is a handle: clicking elsewhere on the pan bar does nothing
            if (scrollGestureActive() || ! panCapRect (h.row).contains (e.getPosition())) { pressed = {}; break; }
            panDragDownX = e.x;
            panDragStartValue = c.pan.load (std::memory_order_relaxed);
            break;
        case Part::tap:
            if (matrixSource (h.ch)) engine.setMatrixSendPre (h.ch, sofMatrix, ! engine.matrixSendPre (h.ch, sofMatrix));
            else engine.setSendPre (h.ch, sofBus, ! engine.sendPre (h.ch, sofBus));
            repaintChannels ({ h.ch });
            break;
        case Part::in:
            if (touchStripLayout (h.row))
            {
                // the touch source label carries both patch directions
                PopupMenu m;
                m.addItem (1, "Entrada..."_t);
                m.addItem (2, "Saída..."_t);
                if (rack.hasUi24RInput (h.ch))
                    m.addItem (3, "Ganho físico UI24R (Input "_t + String (engine.channel (h.ch).inL.load() - 9) + ")..."_t);
                SafePointer<MixerView> safe (this);
                m.showMenuAsync (RackView::menuOptions(), [safe, ch = h.ch] (int r)
                {
                    if (safe == nullptr || r == 0) return;
                    if (r == 3) { safe->rack.showUi24RGain (ch); return; }
                    safe->rack.showIOMenu (ch, r == 1);
                });
            }
            else
                rack.showIOMenu (h.ch, true);
            break;
        case Part::out:
            if (engine.isBus (h.ch) || engine.isMatrix (h.ch)) showBusMenu (h.ch);
            else rack.showIOMenu (h.ch, false);
            break;
        case Part::fader:
        {
            // only the cap is a handle: clicking the empty track does nothing at all
            const auto track = faderTrack (h.row);
            const int capY = capYFor (track, faderPosForChannel (h.ch));
            if (scrollGestureActive() || std::abs (e.y - capY) > roundToInt (capHeight * 0.5f))
            {
                pressed = {};
                break;
            }
            // every selected fader moves with this one, keeping their offsets
            dragStart.clear();
            for (int t : rack.targetsFor (h.ch))
                dragStart.push_back ({ t, faderPosForChannel (t) });
            dragStartY = e.y;
            break;
        }
        default: break;
    }
}

void MixerView::mouseDrag (const MouseEvent& e)
{
    if (pressed.group >= 0)
    {
        if (pressed.part == Part::fader)
            setGroupFromY (pressed.group, groupDragDownY + roundToInt ((float) (e.y - groupDragDownY) * fineFaderFactor()), pressed.row);
        return;
    }
    if (pressed.part == Part::head && ! touchUi())
    {
        // dragging a strip's body pans the mixer; the coloured label (tab) is what reorders
        if (! draggingView && e.getDistanceFromDragStart() > 6)
        {
            draggingView = true;
            if (auto* vp = findParentComponentOfClass<Viewport>())
                viewDragStart = vp->getViewPositionX();
            ++pressToken;
        }
        if (draggingView)
        {
            if (auto* vp = findParentComponentOfClass<Viewport>())
                vp->setViewPosition (viewDragStart - e.getDistanceFromDragStartX(), vp->getViewPositionY());
            return;
        }
    }
    if (e.getDistanceFromDragStart() > 6) ++pressToken;   // moved: not a long press
    if (pressed.part == Part::pan)
    {
        const auto pr = panRect (pressed.row);
        const float target = jlimit (-1.0f, 1.0f, panDragStartValue
                                     + (float) (e.x - panDragDownX) * 2.0f / jmax (1.0f, (float) pr.getWidth()));
        const float delta = target - engine.channel (pressed.ch).pan.load (std::memory_order_relaxed);
        std::vector<int> targets;
        for (int t : rack.targetsFor (pressed.ch))
            if (! engine.isBus (t) && ! engine.isAux (t) && ! engine.isMaster (t) && ! engine.isMatrix (t))
            {
                auto& ch2 = engine.channel (t);
                ch2.pan = jlimit (-1.0f, 1.0f, ch2.pan.load (std::memory_order_relaxed) + delta);
                targets.push_back (t);
            }
        repaintChannels (targets);
        return;
    }
    if (pressed.part == Part::pill)
    {
        if (! draggingPills && ! draggingInsert && e.getDistanceFromDragStart() > 6)
        {
            if (pressed.aux < 0 && std::abs (e.getDistanceFromDragStartX()) > std::abs (e.getDistanceFromDragStartY()))
            {
                draggingInsert = true;   // sideways: move the insert (another strip, or another place in this one)
                insertCopy = e.mods.isAltDown();   // Alt held as the drag starts: a copy on release
            }
            else if (maxPillScroll (pressed.ch) > 0.0f)
                draggingPills = true;    // up/down: scroll the pills
        }
        if (draggingInsert)
        {
            insertDragPos = e.getPosition();
            repaint();
            return;
        }
        if (draggingPills)
            scrollPills (pressed.ch, pillDragStart - (float) e.getDistanceFromDragStartY() - pillScroll (pressed.ch));
        return;
    }
    if (pressed.part == Part::tab && ! engine.isBus (pressed.ch) && ! engine.isAux (pressed.ch) && ! engine.isMatrix (pressed.ch) && e.getDistanceFromDragStart() > 6)
    {
        draggingRow = true;
        rowDragPos = e.getPosition();
        repaint();
        return;
    }
    if (pressed.part != Part::fader)
        return;
    const auto track = faderTrack (pressed.row);
    // shift: extra-fine control; the global fine mode applies its own sensitivity multiplier
    const float perPixel = (e.mods.isShiftDown() ? 0.2f : 1.0f) * fineFaderFactor()
                           / jmax (1.0f, (float) track.getHeight() - capHeight);
    const float delta = (float) (dragStartY - e.y) * perPixel;
    std::vector<int> moving;
    moving.reserve (dragStart.size());
    for (auto [t, startPos] : dragStart)
    {
        setFaderPosForChannel (t, startPos + delta);
        moving.push_back (t);
    }
    repaintChannels (moving);
}

void MixerView::mouseUp (const MouseEvent& e)
{
    ++pressToken;
    if (pressed.group >= 0)
    {
        if (pressed.part == Part::fader)
        {
            engine.resetGroupLever (pressed.group);   // momentary VCA lever: back to 0
            repaint();
        }
        pressed = {};
        return;
    }
    if (draggingView)
    {
        draggingView = false;
        pressed = {};
        return;
    }
    if (pressed.part == Part::pan || pressed.part == Part::tap)
    {
        pressed = {};
        return;
    }
    if (draggingInsert)
    {
        const auto t = dropTargetFor (insertDragPos);
        if (t.ch >= 0)
        {
            if (insertCopy)
            {
                for (int s = 0; s < (int) engine.channel (t.ch).slots.size(); ++s)
                    rack.closeEditor (t.ch, s);   // an insert shifts the later ones along
                engine.copyPlugin (pressed.ch, pressed.slot, t.ch, t.slot);
            }
            else
                engine.movePlugin (pressed.ch, pressed.slot, t.ch, t.slot);   // another strip: the plugin moves there
        }
        draggingInsert = false;
        insertCopy = false;
        pressed = {};
        rack.updateSize();
        rack.changed();
        repaint();
        return;
    }
    if (draggingRow)
    {
        int target = jlimit (0, engine.visibleChannels, (e.x - PAD + (STRIP_W + GAP) / 2) / (STRIP_W + GAP));
        if (target > pressed.row) --target;
        engine.moveRow (pressed.row, jmin (target, engine.visibleChannels - 1));
        draggingRow = false;
        pressed = {};
        rack.updateSize();
        rack.changed();
        repaint();
        return;
    }
    const auto h = hitTest (e.getPosition());
    const bool wasScroll = draggingPills;
    draggingPills = false;
    if (! wasScroll && e.mods.isAltDown() && pressed.part == Part::pill && h.part == Part::pill
        && h.ch == pressed.ch && h.slot >= 0 && h.slot == pressed.slot && ! e.mods.isPopupMenu()
        && ! engine.channel (h.ch).slots[h.slot].isEmpty())
    {
        const auto targets = rack.targetsFor (h.ch);
        for (int target : targets)
            if (h.slot < engine.channel (target).slots.size() && ! engine.channel (target).slots[h.slot].isEmpty())
            {
                rack.closeEditor (target, h.slot);
                engine.removePlugin (target, h.slot);
            }
        rack.changed();
        repaintChannels (targets);
        pressed = {};
        return;
    }
    if (! wasScroll && pressed.part == Part::pill && h.part == Part::pill && h.ch == pressed.ch && ! e.mods.isPopupMenu())
    {
        if (h.aux >= 0 && h.aux == pressed.aux)
            showAuxSendModal (h.ch, h.aux);
        else if (h.aux < 0 && h.slot >= 0 && h.slot == pressed.slot)
        {
            if (touchUi())
            {
                if (engine.channel (h.ch).slots[h.slot].isEmpty()) rack.showPicker (h.ch, h.slot);
                else rack.openEditor (h.ch, h.slot);
            }
            else
            {
                showInsertList (h.ch, h.slot);   // desktop: same tabbed insert screen as Android, focused on this slot
            }
        }
    }
    pressed = {};
}

void MixerView::mouseDoubleClick (const MouseEvent& e)
{
    if (doubleClickHandled)
    {
        doubleClickHandled = false;
        return;
    }
    const auto h = hitTest (e.getPosition());
    if (h.group >= 0)
    {
        if (h.part == Part::tab || h.part == Part::head) startRename (h.row);   // rename; colour via right-click
        return;
    }
    if (h.part == Part::fader)
    {
        if (dbRect (h.row).contains (e.getPosition()))   // only the dB read-out resets; the cap does nothing
        {
            if (gainMode)
            {
                for (int ch : rack.targetsFor (h.ch))
                    if (const int hw = gainInputFor (ch); hw > 0)
                        ui24R->setGainDb (hw, 0.0f);
                repaintChannels (rack.targetsFor (h.ch));
            }
            else
                setGain (rack.targetsFor (h.ch), 0.0f);
        }
    }
    else if (h.part == Part::pan && h.ch >= 0 && panCapRect (h.row).contains (e.getPosition()))
    {
        std::vector<int> targets;
        for (int ch : rack.targetsFor (h.ch))
            if (! engine.isBus (ch) && ! engine.isAux (ch) && ! engine.isMaster (ch) && ! engine.isMatrix (ch))
            {
                engine.channel (ch).pan = 0.0f;
                targets.push_back (ch);
            }
        repaintChannels (targets);
    }
    else if (h.part == Part::tab || h.part == Part::head)
        startRename (h.row);   // double-click the ribbon renames; the colour stays in the right-click menu
}

void MixerView::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const auto h = hitTest (e.getPosition());
    if (h.group >= 0)
    {
        fitChannelState();
        if (groupMemberArea (h.row).contains (e.getPosition()) && maxGroupScroll (h.group) > 0.0f)
        {
            groupScroll[(size_t) h.group] = jlimit (0.0f, maxGroupScroll (h.group),
                groupScrollFor (h.group) - w.deltaY * (float) (pillH() + PILL_GAP) * 3.0f);
            repaint (groupMemberArea (h.row));
            return;
        }
        Component::mouseWheelMove (e, w);
        return;
    }
    if (h.row >= 0 && h.ch >= 0 && pillsArea (h.row).contains (e.getPosition()) && ! e.mods.isShiftDown() && maxPillScroll (h.ch) > 0.0f)
    {
        scrollPills (h.ch, -w.deltaY * (float) (pillH() + PILL_GAP) * 3.0f);   // over the inserts: scroll them
        return;
    }
    if (h.part != Part::fader || e.mods.isShiftDown())
    {
        Component::mouseWheelMove (e, w);   // the viewport scrolls the strips
        return;
    }
    const float step = (e.mods.isCtrlDown() ? 0.1f : 0.5f) * (w.deltaY > 0 ? 1.0f : -1.0f);
    const auto targets = rack.targetsFor (h.ch);
    for (int t : targets)
    {
        if (gainMode)
        {
            setFaderPosForChannel (t, faderPosForChannel (t) + (e.mods.isCtrlDown() ? 0.002f : 0.01f) * (w.deltaY > 0 ? 1.0f : -1.0f));
            continue;
        }
        const float db = gainToDb (faderValue (t));
        const float next = jlimit (-60.5f, 12.0f, (db <= -100.0f ? -60.5f : db) + step);
        setFaderValue (t, next < -60.0f ? 0.0f : dbToGain (next));
    }
    repaintChannels (targets);
}
