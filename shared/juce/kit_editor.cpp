#include "kit_editor.hpp"

namespace kit {

namespace {
const juce::Colour kBg{0xff1d1f22}, kBox{0xff25282c}, kText{0xffe6e6e6}, kDim{0xff7a7d82},
    kAccent{0xffd9a441};
constexpr int kW = 560, kRowH = 30, kPad = 16, kNameW = 150, kReadW = 130;
// grouped controls: boxes kBoxW wide, kGap apart; the shared controls in columns as wide below
constexpr int kBoxW = 520, kGap = 16, kBoxHead = 28, kBoxFoot = 8, kBoxNameW = 104, kBoxInset = 10, kSubH = 18;
constexpr int kSoftNameW = 170;   // the name column of a box with soft rows: the machine's names are longer
constexpr float kPanelPxPerMm = 2.4f;   // the hardware panel's scale (a 19" face is ~1160 px)
float panelScale(const kit::PanelLayout& L) { return L.px_per_mm > 0 ? L.px_per_mm : kPanelPxPerMm; }   // a 1U panel asks for more
constexpr int kPagesH = 30, kPageW = 120;   // the page buttons (Info::pages)
// The tallest an easy-controls window may be, in points: a 14-inch MacBook Pro's screen (1512 x
// 982) shows 947 below the menu bar, and a plugin window's title bar takes about 28 of that; 900
// leaves the rest for the Dock's edge. Three columns of kBoxW3 fit its 1512 width.
constexpr int kMaxEditorH = 900, kBoxW3 = 482;

// Dims a control a program does not use, by its colours. Not Component::setAlpha: that paints the
// component through a transparency layer of its own, and the SP2016's 80 unused rows made one full
// repaint of the window take seconds.
constexpr float kDimAlpha = 0.4f;
void dimControl(juce::Component& c, bool dim) {
    static const int ids[] = {
        juce::Slider::thumbColourId,        juce::Slider::trackColourId,        juce::Slider::backgroundColourId,
        juce::ComboBox::backgroundColourId, juce::ComboBox::textColourId,       juce::ComboBox::outlineColourId,
        juce::ComboBox::arrowColourId,      juce::TextButton::buttonColourId,   juce::TextButton::textColourOffId,
        juce::ToggleButton::textColourId,   juce::ToggleButton::tickColourId,   juce::ToggleButton::tickDisabledColourId,
    };
    auto& lf = c.getLookAndFeel();
    for (int id : ids) {
        if (!lf.isColourSpecified(id)) continue;
        if (!dim) c.removeColour(id);
        else if (id == juce::Slider::thumbColourId)   // opaque, or the track shows through the thumb
            c.setColour(id, lf.findColour(id).interpolatedWith(kBox, 1.0f - kDimAlpha));
        else c.setColour(id, lf.findColour(id).withMultipliedAlpha(kDimAlpha));
    }
}
}  // namespace

Editor::Editor(Processor& p) : AudioProcessorEditor(p), proc_(p) {
    const auto& info = proc_.info();
    auto& lf = getLookAndFeel();
    lf.setColour(juce::Slider::thumbColourId, kAccent);
    lf.setColour(juce::Slider::trackColourId, kAccent.withAlpha(0.6f));
    lf.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff34373c));
    lf.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff2a2d31));
    lf.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff3c4045));
    lf.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2a2d31));

    title_.setText(info.name, juce::dontSendNotification);
    title_.setFont(juce::FontOptions(22.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(title_);


    for (auto& g : info.groups) groups_.push_back(juce::String(g));
    for (auto& prm : info.params) {
        auto r = std::make_unique<Row>();
        if (!prm.group.empty()) {
            const juce::String g(prm.group);
            auto at = std::find(groups_.begin(), groups_.end(), g);
            r->group = int(at - groups_.begin());
            r->pos = prm.group_pos;
            r->section = r->baseSection = juce::String(prm.section);
            if (at == groups_.end()) groups_.push_back(g);
        }
        r->name0 = r->group >= 0 && !prm.short_name.empty() ? prm.short_name : prm.name;
        r->name.setText(r->name0, juce::dontSendNotification);
        r->soft = prm.soft;
        r->name.setColour(juce::Label::textColourId, kText);
        r->readout.setColour(juce::Label::textColourId, kAccent);
        r->readout.setJustificationType(juce::Justification::centredRight);
        r->readout.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        addAndMakeVisible(r->name);
        addAndMakeVisible(r->readout);
        if (prm.kind == Param::Choice) {
            r->combo = std::make_unique<juce::ComboBox>();
            for (size_t i = 0; i < prm.choices.size(); i++) r->combo->addItem(prm.choices[i], int(i) + 1);
            r->ca = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.params, prm.id, *r->combo);
        } else if (prm.kind == Param::Bool && prm.momentary) {
            r->push = std::make_unique<juce::TextButton>(prm.button.empty() ? prm.name : prm.button);
            r->momentary = std::make_unique<Momentary>();
            r->momentary->param = proc_.params.getParameter(prm.id);
            r->push->onStateChange = [b = r->push.get(), m = r->momentary.get()] { b->isDown() ? m->down() : m->up(); };
        } else if (prm.kind == Param::Bool) {
            r->toggle = std::make_unique<juce::ToggleButton>();
            r->ba = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(proc_.params, prm.id, *r->toggle);
        } else {
            r->slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
            r->sa = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc_.params, prm.id, *r->slider);
            if (prm.no_default) r->slider->setDoubleClickReturnValue(false, 0.0);   // after the attachment, which sets it
            r->fullRange = r->slider->getNormalisableRange();
            r->named = std::make_unique<juce::ComboBox>();
            r->named->setTooltip(prm.help);
            r->named->onChange = [this, row = r.get(), id = prm.id, lo = prm.min] {
                auto* p = dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(id));
                const int k = row->named->getSelectedId() - 1;
                if (!p || k < 0) return;
                // the plain value the name stands for: Readouts::Choice::values, or min + its place
                const float plain = k < int(row->valuesShown.size()) ? row->valuesShown[size_t(k)] : lo + float(k);
                const float v = p->convertTo0to1(plain);
                if (std::abs(v - p->getValue()) < 1e-6f) return;
                p->beginChangeGesture();
                p->setValueNotifyingHost(v);
                p->endChangeGesture();
            };
            addChildComponent(*r->named);
        }
        addAndMakeVisible(r->control());
        if (prm.tempo_sync) {
            r->sync = std::make_unique<juce::ComboBox>();
            r->sync->addItemList(Processor::syncChoices(), 1);
            r->syncA = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.params, Processor::syncId(prm), *r->sync);
            r->sync->setTooltip(prm.unit == "Hz"
                                    ? "Follow the host tempo: one cycle per this note value (T triplet, D dotted), within "
                                      "the control's range. Off: the control sets it."
                                    : "Follow the host tempo: the time is this note value (T triplet, D dotted), within the "
                                      "control's range. Off: the control sets it.");
            addAndMakeVisible(*r->sync);
        }
        r->name.setTooltip(prm.help);
        if (auto* tc = dynamic_cast<juce::SettableTooltipClient*>(r->control())) tc->setTooltip(prm.help);
        rows_.push_back(std::move(r));
    }
    if (!info.own_mix) {   // the kit's wet/dry, after the machine's own controls
        auto r = std::make_unique<Row>();
        r->name.setText("Mix", juce::dontSendNotification);
        r->name.setColour(juce::Label::textColourId, kText);
        r->readout.setColour(juce::Label::textColourId, kAccent);
        r->readout.setJustificationType(juce::Justification::centredRight);
        r->readout.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        r->slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
        r->sa = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc_.params, "mix", *r->slider);
        if (!info.mix_group.empty()) {
            auto at = std::find(groups_.begin(), groups_.end(), juce::String(info.mix_group));
            r->group = int(at - groups_.begin());
            r->pos = 1 << 20;   // last in its box
            if (at == groups_.end()) groups_.push_back(juce::String(info.mix_group));
        }
        const char* help = "Dry signal against the effect, after the machine: 100 % is the effect alone, as the hardware gives it.";
        r->name.setTooltip(help);
        r->slider->setTooltip(help);
        addAndMakeVisible(r->name);
        addAndMakeVisible(r->readout);
        addAndMakeVisible(r->control());
        rows_.push_back(std::move(r));
    }

    // pages: which boxes each shows, and the boxes' names without the page's prefix
    groupPage_.assign(groups_.size(), -1);
    groupTitle_ = groups_;
    for (size_t g = 0; g < groups_.size(); g++)
        for (size_t k = 0; k < info.pages.size(); k++) {
            const juce::String pre(info.pages[k].prefix);
            if (pre.isNotEmpty() && groups_[g].startsWith(pre)) {
                groupPage_[g] = int(k);
                groupTitle_[g] = groups_[g].substring(pre.length());
                break;
            }
        }
    groupWide_.assign(groups_.size(), false);
    for (auto& w : info.wide_groups) {
        auto at = std::find(groups_.begin(), groups_.end(), juce::String(w));
        if (at != groups_.end()) groupWide_[size_t(at - groups_.begin())] = true;
    }
    for (size_t k = 0; k < info.pages.size(); k++) {
        auto b = std::make_unique<juce::TextButton>(juce::String(info.pages[k].label));
        b->setRadioGroupId(1);
        b->setClickingTogglesState(true);
        b->setColour(juce::TextButton::buttonOnColourId, kAccent.withAlpha(0.85f));
        b->setColour(juce::TextButton::textColourOnId, kBg);
        b->setToggleState(int(k) == proc_.editorPage, juce::dontSendNotification);
        b->onClick = [this, k] { setPage(int(k)); };
        addAndMakeVisible(*b);
        pageButtons_.push_back(std::move(b));
    }

    presets_.setTextWhenNothingSelected("Presets");
    presets_.setTextWhenNoChoicesAvailable("(load the ROMs first)");
    presets_.onChange = [this] {
        const int id = presets_.getSelectedId();
        presets_.setSelectedId(0, juce::dontSendNotification);
        if (id == kChooseRomsItem) {
            chooseRoms();
            return;
        }
        if (id >= 1 && id <= int(presetList_.size())) proc_.applyPreset(presetList_[size_t(id - 1)]);
    };
    addAndMakeVisible(presets_);
    romsButton_.onClick = [this] { chooseRoms(); };
    addAndMakeVisible(romsButton_);
    status_.setColour(juce::Label::textColourId, kDim);
    status_.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(status_);

    if (proc_.hasPanel()) {
        panelView_ = std::make_unique<PanelView>(proc_);
        panelView_->setTooltip(juce::String::fromUTF8(info.panel.notes.c_str()));
        addChildComponent(*panelView_);
        modeButton_.onClick = [this] { setMode(!proc_.hardwareMode()); };
        modeButton_.setTooltip("Switch between the hardware panel (the real keys, displays and LEDs) and the easy controls");
        addAndMakeVisible(modeButton_);
    }
    timerCallback();
    setResizable(true, true);   // scaled as a whole, its proportions kept (layoutSize)
    setMode(proc_.hardwareMode());
    startTimerHz(30);
}

void Editor::setMode(bool hardware) {
    proc_.setHardwareMode(hardware);
    hardware = proc_.hardwareMode();
    modeButton_.setButtonText(hardware ? "Easy controls" : "Hardware panel");
    if (panelView_) {
        panelView_->setVisible(hardware);
        if (!hardware) panelView_->releaseAll();
    }
    showRows();
    layoutSize();
}

bool Editor::groupOnPage(int g) const {
    return g < 0 || g >= int(groupPage_.size()) || groupPage_[size_t(g)] < 0 || groupPage_[size_t(g)] == proc_.editorPage;
}

bool Editor::pageHasRows(int page) const {
    for (auto& r : rows_)
        if (r->group >= 0 && r->group < int(groupPage_.size()) && groupPage_[size_t(r->group)] == page && !r->hidden) return true;
    return false;
}

bool Editor::rowShown(const Row& r) const {
    if (proc_.hardwareMode()) return &r == mixRow();   // the kit's Mix is not on any panel: it stays
    return !r.hidden && groupOnPage(r.group);
}

void Editor::showRows() {
    for (auto& r : rows_) {
        const bool show = rowShown(*r);
        r->name.setVisible(show);
        r->readout.setVisible(show);
        r->control()->setVisible(show && !r->meter);
        if (r->named) (r->useNamed ? (juce::Component*)r->slider.get() : r->named.get())->setVisible(false);
        if (r->sync) r->sync->setVisible(show && !proc_.hardwareMode());
    }
    const bool hideEmpty = proc_.info().hide_unused;
    for (size_t k = 0; k < pageButtons_.size(); k++)
        pageButtons_[k]->setVisible(!proc_.hardwareMode() && pagesShown() && (!hideEmpty || pageHasRows(int(k))));
}

void Editor::setPage(int page) {
    proc_.editorPage = std::clamp(page, 0, std::max(0, int(pageButtons_.size()) - 1));
    for (size_t k = 0; k < pageButtons_.size(); k++) pageButtons_[k]->setToggleState(int(k) == proc_.editorPage, juce::dontSendNotification);
    showRows();
    layoutSize();
}

// The layout is made at a native size (one per mode) and drawn scaled to the window: the window
// keeps the native proportions, between half and three times the native size.
void Editor::layoutSize() {
    if (proc_.hardwareMode()) {
        const auto& L = proc_.info().panel;
        const int w = int(std::lround(L.width * panelScale(L))), h = int(std::lround(L.height * panelScale(L)));
        nativeW_ = w + 2 * kPad;
        nativeH_ = kPad + 30 + 8 + h + 12 + 28 + 8 + 20 + kPad;
    } else {
        const int g = int(groups_.size());
        nativeW_ = g ? 2 * kPad + columns() * boxW() + (columns() - 1) * kGap : kW;
        nativeH_ = chromeH() + easyHeight();
    }
    const float scale = std::clamp(proc_.editorScale, 0.5f, 3.0f);
    setResizeLimits(nativeW_ / 2, nativeH_ / 2, nativeW_ * 3, nativeH_ * 3);
    if (auto* c = getConstrainer()) c->setFixedAspectRatio(double(nativeW_) / double(nativeH_));
    setSize(int(std::lround(nativeW_ * scale)), int(std::lround(nativeH_ * scale)));
    resized();
}

int Editor::chromeH() const { return kPad + 30 + 12 + (pagesShown() ? kPagesH + 12 : 0) + 12 + 28 + 8 + 20 + kPad; }

int Editor::columns() const {
    const auto gs = shownGroups();
    for (int g : gs)
        if (isWide(g)) return 2;   // a wide box takes two columns: no third
    const int n = int(gs.size()), two = std::min(2, n);
    if (!proc_.info().hide_unused || n < 3) return two;
    int shared = 0;
    groupCounts(shared);
    auto tall = [&](int cols) {
        int h = 0;
        stacked(h, cols);
        if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
        return chromeH() + h;
    };
    return tall(2) > kMaxEditorH ? 3 : 2;
}

int Editor::boxW() const { return columns() == 3 ? kBoxW3 : kBoxW; }

std::vector<int> Editor::groupCounts(int& shared) const {
    std::vector<int> n(groups_.size(), 0);
    shared = 0;
    for (auto& r : rows_)
        if (rowShown(*r)) r->group >= 0 ? n[size_t(r->group)]++ : shared++;
    return n;
}

std::vector<int> Editor::shownGroups() const {
    int shared = 0;
    const auto n = groupCounts(shared);
    std::vector<int> out;
    for (size_t g = 0; g < n.size(); g++)
        if (n[g] > 0) out.push_back(int(g));
    return out;
}

// Info::hide_unused: each box goes under the last one in its column, in the groups' order. First
// each to the shorter column; then, with two columns, any choice of columns that makes the page
// shorter, the first two boxes heading the two columns. Boxes whose titles differ only in a
// trailing number ("Delay 1", "Delay 2") keep reading order: a later one never in a column left
// of an earlier one.
std::vector<Editor::Placed> Editor::stacked(int& height, int cols) const {
    const auto gs = shownGroups();
    const size_t n = gs.size();
    if (cols <= 0) cols = std::max(1, columns());
    std::vector<int> h(n), run(n, -1);
    std::vector<char> wide(n);
    auto stem = [this](int g) {
        const juce::String t = groupTitle_[size_t(g)];
        int k = t.length();
        while (k > 0 && juce::CharacterFunctions::isDigit(t[k - 1])) k--;
        return k < t.length() && k > 1 && t[k - 1] == ' ' ? t.substring(0, k - 1) : juce::String();
    };
    for (size_t i = 0; i < n; i++) {
        h[i] = kBoxHead + boxBodyH(gs[i]) + kBoxFoot;
        wide[i] = isWide(gs[i]);
        if (i > 0 && !wide[i] && !wide[i - 1] && stem(gs[i]).isNotEmpty() && stem(gs[i]) == stem(gs[i - 1]))
            run[i] = 1;   // follows the box before
    }
    // a wide box under everything so far, across both columns
    auto under = [&](std::vector<int>& colH, size_t i) {
        const int top = *std::max_element(colH.begin(), colH.end());
        const int y = top ? top + kGap : 0;
        std::fill(colH.begin(), colH.end(), y + h[i]);
        return y;
    };
    auto pack = [&](const std::vector<int>& col, std::vector<Placed>* out) {
        std::vector<int> colH(size_t(cols), 0);
        for (size_t i = 0; i < n; i++) {
            if (wide[i]) {
                const int y = under(colH, i);
                if (out) out->push_back({gs[i], -1, y, h[i]});
                continue;
            }
            const int c = col[i];
            const int y = colH[size_t(c)] ? colH[size_t(c)] + kGap : 0;
            if (out) out->push_back({gs[i], c, y, h[i]});
            colH[size_t(c)] = y + h[i];
        }
        return *std::max_element(colH.begin(), colH.end());
    };
    auto inOrder = [&](const std::vector<int>& col) {
        for (size_t i = 1; i < n; i++)
            if (run[i] > 0 && col[i] < col[i - 1]) return false;
        return true;
    };
    std::vector<int> best(n, 0);
    {
        std::vector<int> colH(size_t(cols), 0);
        for (size_t i = 0; i < n; i++) {
            if (wide[i]) {
                under(colH, i);
                continue;
            }
            int c = int(std::min_element(colH.begin(), colH.end()) - colH.begin());
            if (run[i] > 0) c = std::max(c, best[i - 1]);
            best[i] = c;
            colH[size_t(c)] += (colH[size_t(c)] ? kGap : 0) + h[i];
        }
    }
    int bestH = pack(best, nullptr);
    if (cols == 2 && n >= 2 && n <= 16) {
        std::vector<int> col(n);
        for (uint32_t m = 0; m < (1u << n); m++) {
            if ((m & 3u) != 2u) continue;   // the first box on the left, the second on the right
            for (size_t i = 0; i < n; i++) col[i] = int(m >> i & 1u);
            if (!inOrder(col)) continue;
            const int ht = pack(col, nullptr);
            if (ht < bestH) bestH = ht, best = col;
        }
    }
    if (cols == 3 && n >= 3 && n <= 11) {   // the first three boxes heading the three columns
        std::vector<int> col(n);
        uint32_t all = 1;
        for (size_t i = 3; i < n; i++) all *= 3;
        for (uint32_t m = 0; m < all; m++) {
            col[0] = 0, col[1] = 1, col[2] = 2;
            for (size_t i = 3, r = m; i < n; i++, r /= 3) col[i] = int(r % 3);
            if (!inOrder(col)) continue;
            const int ht = pack(col, nullptr);
            if (ht < bestH) bestH = ht, best = col;
        }
    }
    std::vector<Placed> out;
    height = n ? pack(best, &out) : 0;
    return out;
}

std::vector<Editor::Row*> Editor::boxRows(int g) const {
    std::vector<Row*> members;
    for (auto& r : rows_)
        if (r->group == g && rowShown(*r)) members.push_back(r.get());
    std::stable_sort(members.begin(), members.end(), [](Row* a, Row* b) { return a->pos < b->pos; });
    return members;
}

int Editor::segmentH(const std::vector<Row*>& rows, size_t from, size_t to) const {
    int h = 0;
    for (size_t i = from; i < to; i++) {   // a sub-heading over the first of each run, and atop the column
        if (rows[i]->section.isNotEmpty() && (i == from || rows[i]->section != rows[i - 1]->section)) h += kSubH;
        h += kRowH;
    }
    return h;
}

size_t Editor::wideSplit(int g, int* leftH, int* rightH) const {
    const auto rows = boxRows(g);
    size_t s = 0;   // the fewest rows on the left that leave it at least as tall as the right
    while (s < rows.size() && segmentH(rows, 0, s) < segmentH(rows, s, rows.size())) s++;
    if (leftH) *leftH = segmentH(rows, 0, s);
    if (rightH) *rightH = segmentH(rows, s, rows.size());
    return s;
}

int Editor::boxBodyH(int g) const {
    if (isWide(g)) {
        int l = 0, r = 0;
        wideSplit(g, &l, &r);
        return std::max(l, r);
    }
    const auto rows = boxRows(g);
    return segmentH(rows, 0, rows.size());
}

std::vector<std::vector<int>> Editor::gridRows() const {
    std::vector<std::vector<int>> out;
    std::vector<int> row;
    const int cols = std::max(1, columns());
    for (int g : shownGroups()) {
        if (isWide(g)) {
            if (!row.empty()) out.push_back(row), row.clear();
            out.push_back({g});
            continue;
        }
        row.push_back(g);
        if (int(row.size()) == cols) out.push_back(row), row.clear();
    }
    if (!row.empty()) out.push_back(row);
    return out;
}

// Boxes two to a row (each row as tall as its tallest box; with Info::hide_unused stacked per
// column instead), then the shared controls in as many columns.
int Editor::easyHeight() const {
    if (groups_.empty()) return int(std::count_if(rows_.begin(), rows_.end(), [this](auto& r) { return rowShown(*r); })) * kRowH;
    int shared = 0;
    auto n = groupCounts(shared);
    if (proc_.info().hide_unused) {
        int h = 0;
        stacked(h);
        const int cols = std::max(1, columns());
        if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
        return h;
    }

    const int cols = std::max(1, columns());
    int h = 0;
    for (auto& gr : gridRows()) {
        int most = 0;
        for (int g : gr) most = std::max(most, boxBodyH(g));
        h += (h ? kGap : 0) + kBoxHead + most + kBoxFoot;
    }
    if (shared) h += 12 + (shared + cols - 1) / cols * kRowH;
    return h;
}

Editor::~Editor() { stopTimer(); }

void Editor::paint(juce::Graphics& g) {
    g.fillAll(kBg);
    if (proc_.hardwareMode() || boxes_.empty() || nativeW_ <= 0) return;
    g.addTransform(juce::AffineTransform::scale(float(getWidth()) / float(nativeW_)));   // as the children
    for (auto& [rect, grp] : boxes_) {
        auto box = rect.toFloat();
        g.setColour(kBox);
        g.fillRoundedRectangle(box, 6.0f);
        g.setColour(juce::Colour(0xff3a3e43));
        g.drawRoundedRectangle(box.reduced(0.5f), 6.0f, 1.0f);
        g.setColour(kText);
        g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        g.drawText(groupTitle_[size_t(grp)], rect.withHeight(kBoxHead).reduced(kBoxInset, 0), juce::Justification::centredLeft);
    }
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    for (auto& [rect, text] : subheads_) {   // a sub-heading: small, dimmed, with a rule to the box's edge
        g.setColour(kText.withAlpha(0.6f));
        g.drawText(text, rect.withTrimmedTop(3), juce::Justification::centredLeft);
        const float x = float(rect.getX()) + juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text) + 8.0f;
        g.setColour(juce::Colour(0xff3a3e43));
        g.drawHorizontalLine(rect.getY() + 1 + (rect.getHeight() + 3) / 2, x, float(rect.getRight()));
    }
}

void Editor::resized() {
    if (nativeW_ <= 0 || nativeH_ <= 0) return;
    const float scale = float(getWidth()) / float(nativeW_);
    proc_.editorScale = scale;
    layoutNative();
    repaint();   // the boxes
    // The resize corner is placed by JUCE in window coordinates, so it stays unscaled.
    for (auto* c : getChildren())
        if (c != &tooltips_ && c != resizableCorner.get()) c->setTransform(juce::AffineTransform::scale(scale));
}

void Editor::layoutNative() {
    auto b = juce::Rectangle<int>(nativeW_, nativeH_).reduced(kPad);
    auto top = b.removeFromTop(30);
    if (panelView_) modeButton_.setBounds(top.removeFromRight(140).reduced(0, 2));
    title_.setBounds(top);
    if (proc_.hardwareMode() && panelView_) {
        b.removeFromTop(8);
        const auto& L = proc_.info().panel;
        panelView_->setBounds(b.removeFromTop(int(std::lround(L.height * panelScale(L)))).withWidth(int(std::lround(L.width * panelScale(L)))));
        b.removeFromTop(12);
        auto bar = b.removeFromTop(28);
        if (romsShown_) {
            romsButton_.setBounds(bar.removeFromRight(140));
            bar.removeFromRight(8);
        }
        // The presets menu at the panel's right end, the kit's wet/dry under its left. Under a panel
        // too narrow for both at full width (the DRE-2000's is 170 mm) the menu keeps only room for
        // its word and arrow (the list it opens is as wide as its names), or gives way to the ROMs
        // button, which does its job until the ROMs load; the readout room for "100 % wet"; and
        // the slider takes what is left.
        auto* m = mixRow();
        const bool narrow = m && bar.getWidth() < 48 + 280 + 10 + 96 + 12 + 320;
        presets_.setBounds(bar.removeFromRight(!narrow ? 320 : romsShown_ ? 0 : 120));
        if (m) {
            const int readW = narrow ? 80 : 96;
            m->name.setBounds(bar.removeFromLeft(48));
            m->control()->setBounds(bar.removeFromLeft(std::clamp(bar.getWidth() - 10 - readW - 12, 0, 280)));
            bar.removeFromLeft(10);
            m->readout.setBounds(bar.removeFromLeft(readW));
        }
        b.removeFromTop(8);
        status_.setBounds(b.removeFromTop(20));
        return;
    }
    b.removeFromTop(12);
    if (pagesShown()) {
        auto bar = b.removeFromTop(kPagesH);
        for (auto& pb : pageButtons_) {
            if (!pb->isVisible()) continue;   // a page with nothing to show
            pb->setBounds(bar.removeFromLeft(kPageW));
            bar.removeFromLeft(8);
        }
        b.removeFromTop(12);
    }
    auto place = [](Row& r, juce::Rectangle<int> row, int nameW) {
        r.name.setBounds(row.removeFromLeft(nameW));
        r.readout.setBounds(row.removeFromRight(kReadW));
        if (r.sync) r.sync->setBounds(row.removeFromRight(76).reduced(2, 3));
        auto c = row.reduced(6, 3);
        if (r.toggle) c = c.withWidth(40);
        if (r.push) c = c.withWidth(140);
        r.control()->setBounds(c);
    };
    boxes_.clear();
    subheads_.clear();
    if (groups_.empty()) {
        for (auto& r : rows_)
            if (rowShown(*r)) place(*r, b.removeFromTop(kRowH), kNameW);
    } else {
        const int cols = std::max(1, columns());
        auto rows = b.removeFromTop(easyHeight());
        int nShared = 0;
        auto n = groupCounts(nShared);
        const auto gs = shownGroups();
        std::vector<Row*> shared;
        for (auto& r : rows_)
            if (r->group < 0 && rowShown(*r)) shared.push_back(r.get());
        const int bw = boxW();   // narrower in three columns
        auto fill = [&](juce::Rectangle<int> box, int g) {
            boxes_.push_back({box, g});
            bool soft = false;   // the machine names this box's rows (Param::soft): a wider name column
            for (auto& r : rows_) soft |= r->group == g && r->soft;
            const auto members = boxRows(g);
            auto column = [&](juce::Rectangle<int> in, size_t from, size_t to) {
                in.removeFromTop(kBoxHead);
                for (size_t k = from; k < to; k++) {
                    auto* r = members[k];
                    if (r->section.isNotEmpty() && (k == from || r->section != members[k - 1]->section))
                        subheads_.push_back({in.removeFromTop(kSubH), r->section});
                    place(*r, in.removeFromTop(kRowH), soft ? kSoftNameW : kBoxNameW);
                }
            };
            // a wide box: down its left half, then its right, each half lined up with a column's boxes
            const size_t split = isWide(g) ? wideSplit(g) : members.size();
            column(box.withWidth(bw).reduced(kBoxInset, 0), 0, split);
            if (split < members.size()) column(box.withTrimmedLeft(bw + kGap).reduced(kBoxInset, 0), split, members.size());
        };
        if (proc_.info().hide_unused) {
            int h = 0;
            for (auto& p : stacked(h))
                fill({rows.getX() + std::max(0, p.col) * (bw + kGap), rows.getY() + p.y, p.col < 0 ? 2 * bw + kGap : bw, p.h},
                     p.group);
            rows.removeFromTop(h);
        }
        bool first = true;
        for (auto& gr : proc_.info().hide_unused ? std::vector<std::vector<int>>{} : gridRows()) {
            int most = 0;
            for (int g : gr) most = std::max(most, boxBodyH(g));
            if (!first) rows.removeFromTop(kGap);
            first = false;
            auto area = rows.removeFromTop(kBoxHead + most + kBoxFoot);
            for (int g : gr) {
                auto box = area.removeFromLeft(isWide(g) ? 2 * bw + kGap : bw);
                area.removeFromLeft(kGap);
                fill(box, g);
            }
        }
        if (!shared.empty()) {
            rows.removeFromTop(12);
            const int per = (int(shared.size()) + cols - 1) / cols;
            for (int k = 0; k < cols; k++) {
                auto col = rows.removeFromLeft(boxW()).reduced(kBoxInset, 0);
                rows.removeFromLeft(kGap);
                for (int j = k * per; j < std::min(int(shared.size()), (k + 1) * per); j++)
                    place(*shared[size_t(j)], col.removeFromTop(kRowH), kNameW);
            }
        }
    }
    b.removeFromTop(12);
    auto bar = b.removeFromTop(28);
    if (romsShown_) {
        romsButton_.setBounds(bar.removeFromRight(140));
        bar.removeFromRight(8);
    }
    presets_.setBounds(bar);
    b.removeFromTop(8);
    status_.setBounds(b.removeFromTop(20));
}

void Editor::timerCallback() {
    if (panelView_ && panelView_->isVisible()) panelView_->refresh();
    auto r = proc_.host().readouts();
    const auto& info = proc_.info();
    bool have = proc_.host().has_machine();
    bool relayout = false;
    for (size_t i = 0; i < rows_.size(); i++) {
        auto& row = *rows_[i];
        juce::String text;
        bool used = true;
        const juce::String id = i < info.params.size() ? juce::String(info.params[i].id) : juce::String("mix");
        if (have && i < info.params.size() && i < r.param.size()) {
            text = r.param[i];
            used = !text.isEmpty();
            if (text.trim().isEmpty()) text = {};   // only spaces: in use, the control says it
        } else if (i < info.params.size()) {   // no machine: the value itself, plainly
            const auto& prm = info.params[i];
            const float v = proc_.params.getRawParameterValue(id)->load();
            const auto span = prm.max - prm.min;
            if (prm.kind == Param::Int) text = juce::String(juce::roundToInt(v));
            else if (prm.kind == Param::Float) text = juce::String(v, span >= 100 ? 0 : span >= 10 ? 1 : 2);
            if (text.isNotEmpty() && !prm.unit.empty()) text << " " << juce::String::fromUTF8(prm.unit.c_str());
        } else if (auto* prm = proc_.params.getParameter(id)) {
            text = prm->getCurrentValueAsText();
        }
        bool unnamed = false;   // a soft slot the machine gives no name now
        if (row.soft) {   // the machine's name for it now (Readouts::label), else the table's
            const juce::String label = have && i < r.label.size() ? juce::String::fromUTF8(r.label[i].c_str()).trim() : juce::String();
            unnamed = label.isEmpty();
            const juce::String name = label.isEmpty() ? row.name0 : label;
            if (row.name.getText() != name) row.name.setText(name, juce::dontSendNotification);
            if (!have) text = {};   // a slot's number means nothing without the machine
        }
        if (row.group >= 0 && i < info.params.size()) {   // the machine's sub-heading for it now
            const Readouts::Choice* ch = have && r.choices && i < r.choices->size() ? &(*r.choices)[i] : nullptr;
            const juce::String sec = ch && ch->section ? juce::String::fromUTF8(ch->section->c_str()) : row.baseSection;
            if (sec != row.section) row.section = sec, relayout = true;
        }
        if (i < info.params.size()) {   // a meter: the readout alone (Readouts::Choice::meter)
            const bool m = have && r.choices && i < r.choices->size() && (*r.choices)[i].meter;
            if (m != row.meter) row.meter = m, relayout = true;
        }
        if (row.named && i < info.params.size()) {   // the machine's names and live range (Readouts::choices)
            const Readouts::Choice* ch = have && r.choices && i < r.choices->size() ? &(*r.choices)[i] : nullptr;
            const bool want = ch && !ch->names.empty();
            static const std::vector<float> kNone;   // values that do not match the names are not used
            const auto& vals = want && ch->values.size() == ch->names.size() ? ch->values : kNone;
            if (want && (row.namesShown != ch->names || row.valuesShown != vals)) {
                row.named->clear(juce::dontSendNotification);
                for (size_t k = 0; k < ch->names.size(); k++) row.named->addItem(juce::String::fromUTF8(ch->names[k].c_str()), int(k) + 1);
                row.namesShown = ch->names;
                row.valuesShown = vals;
            }
            if (want != row.useNamed) row.useNamed = want, relayout = true;
            if (want && !row.named->isPopupActive()) {
                auto* p = dynamic_cast<juce::RangedAudioParameter*>(proc_.params.getParameter(id));
                const float plain = p ? p->convertFrom0to1(p->getValue()) : info.params[i].min;
                int sel = int(std::lround(plain - info.params[i].min)) + 1;
                if (!row.valuesShown.empty()) {   // the name whose value is nearest
                    sel = 1;
                    for (size_t k = 1; k < row.valuesShown.size(); k++)
                        if (std::abs(row.valuesShown[k] - plain) < std::abs(row.valuesShown[size_t(sel - 1)] - plain)) sel = int(k) + 1;
                }
                row.named->setSelectedId(sel >= 1 && sel <= int(ch->names.size()) ? sel : 0, juce::dontSendNotification);
            }
            const int top = ch ? ch->top : -1;
            if (top != row.topShown) {
                row.topShown = top;
                auto range = row.fullRange;
                if (top > range.start && top < range.end) range.end = top;
                const double v = row.slider->getValue();
                row.slider->setNormalisableRange(range);
                row.slider->setValue(v, juce::dontSendNotification);
            }
        }
        const int sc = row.sync ? proc_.syncChoice(i) : 0;
        if (sc > 0 && used) text = Processor::syncChoices()[sc] + juce::String(juce::CharPointer_UTF8(" \xc2\xb7 ")) + text;
        // a dropdown's readout that only says what the dropdown says ("Room 3", "1 AMBIENCE") is left blank
        auto* list = row.useNamed ? row.named.get() : row.combo.get();
        if (used && list && list->getText().isNotEmpty() && text.endsWith(list->getText())) text = {};
        row.readout.setText(used ? text : juce::String(juce::CharPointer_UTF8("\xe2\x80\x94")), juce::dontSendNotification);
        const bool nameDim = !used;
        if (nameDim != row.nameDim) {
            row.nameDim = nameDim;
            row.name.setColour(juce::Label::textColourId, kText.withMultipliedAlpha(nameDim ? kDimAlpha : 1.0f));
        }
        juce::Component* dim = !used || sc != 0 ? row.control() : nullptr;   // synced: the tempo sets it
        if (dim != row.dimmed) {
            if (row.dimmed) dimControl(*row.dimmed, false);
            if (dim) dimControl(*dim, true);
            row.dimmed = dim;
        }
        // with no machine nothing says what is used: the paged boxes (one engine's, one
        // algorithm's...) go, the rest stays, so the window is the ROM button and a few controls
        const bool paged = row.group >= 0 && row.group < int(groupPage_.size()) && groupPage_[size_t(row.group)] >= 0;
        // a soft slot means nothing without the machine or its name for it: never shown as "Param 3"
        // Param::listed: a list or nothing, never its bare number (no machine, or no names from it)
        const bool bare = i < info.params.size() && info.params[i].listed &&
                          !(have && r.choices && i < r.choices->size() && !(*r.choices)[i].names.empty());
        const bool hide = (i < info.params.size() && info.params[i].hidden) ||
                          (info.hide_unused && (have ? !used || unnamed : paged || row.soft)) || bare;
        if (hide != row.hidden) row.hidden = hide, relayout = true;
    }
    if (have != haveShown_) haveShown_ = have, relayout = true;   // the page buttons come and go with it
    // a page left with nothing to show (a unit joined to another) gives way to the first page with rows
    if (have && info.hide_unused && !pageButtons_.empty() && !pageHasRows(proc_.editorPage))
        for (int k = 0; k < int(pageButtons_.size()); k++)
            if (pageHasRows(k)) {
                proc_.editorPage = k;   // the buttons' check below shows it
                break;
            }
    // a state restored while open (the host's undo, a preset) can change the page or the mode
    if (!pageButtons_.empty() && !pageButtons_[size_t(std::clamp(proc_.editorPage, 0, int(pageButtons_.size()) - 1))]->getToggleState()) {
        setPage(proc_.editorPage);
        relayout = false;
    }
    if (panelView_ && panelView_->isVisible() != proc_.hardwareMode()) {
        setMode(proc_.hardwareMode());
        relayout = false;
    }
    if (relayout) {
        showRows();
        layoutSize();
    }
    // only when something needs attention (no ROMs, a ROM problem, the machine's own notes); the
    // ROM set in use is on the ROM button's tooltip
    juce::String st = proc_.statusOk() ? juce::String() : proc_.status();
    if (!r.status.empty()) st += (st.isEmpty() ? "" : "  |  ") + juce::String(r.status);
    status_.setText(st, juce::dontSendNotification);
    romsButton_.setTooltip(proc_.statusOk() ? "In use: " + proc_.status() : juce::String("Choose the ROM files or their folder, or drop them on the window"));
    if (have && presets_.getNumItems() == 0) refreshPresets();
    // Once a full ROM set runs, the button goes: choosing other ROMs is the presets menu's last item
    // (or a drop on the window).
    if (romsShown_ != !proc_.statusOk()) {
        romsShown_ = !proc_.statusOk();
        romsButton_.setVisible(romsShown_);
        resized();
    }
}

Editor::Row* Editor::mixRow() const {
    return !proc_.info().own_mix && rows_.size() > proc_.info().params.size() ? rows_.back().get() : nullptr;
}

void Editor::refreshPresets() {
    presetList_ = proc_.host().presets();
    presets_.clear(juce::dontSendNotification);
    for (size_t i = 0; i < presetList_.size(); i++) presets_.addItem(presetList_[i].name, int(i) + 1);
    if (!presetList_.empty()) presets_.addSeparator();
    presets_.addItem("Choose other ROMs...", kChooseRomsItem);
}

void Editor::chooseRoms() {
    chooser_ = std::make_unique<juce::FileChooser>("Choose the ROM files or their folder", juce::File(), "*");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::canSelectDirectories |
                              juce::FileBrowserComponent::canSelectMultipleItems,
                          [this](const juce::FileChooser& fc) {
                              juce::StringArray paths;
                              for (auto& f : fc.getResults()) paths.add(f.getFullPathName());
                              if (!paths.isEmpty()) {
                                  proc_.loadRoms(paths);
                                  presetList_.clear();
                                  presets_.clear(juce::dontSendNotification);
                              }
                          });
}

void Editor::filesDropped(const juce::StringArray& files, int, int) {
    proc_.loadRoms(files);
    presetList_.clear();
    presets_.clear(juce::dontSendNotification);
}

}  // namespace kit
