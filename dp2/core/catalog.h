// catalog.h - every DP/2 algorithm's entries, as names for an editor's rows, built at boot from the user's ROMs
// by drawing each entry's page with the OS's own code (pagereader.h). Nothing in this file comes from the ROMs.
//
// Per entry: a short label, the kind of value (a number, a choice of words, a meter) and the values the OS takes.
// A label is the entry's own name on its page, after the part of the page's heading that is not the
// algorithm's: "Decay" ("Hall" over "Decay=2.15 sec"), "Predelay Time" ("Hall Predelay" over "Time=6"), "LFO
// Rate" ("8V Chorus LFO" over "Rate=27"). The algorithm's part is the heading's leading words that match its
// name (entry 0's value: "Hall Reverb", "8 Voice Chorus"), or that head a part of it ("Amp" over several pages
// of Guitar Amp 1, "Large Plate" in Plate-Chorus). Where that leaves two entries the same, those words come
// back, nearest first ("Plate Feedback", "Chorus Feedback"). A heading whose labels run past 20 letters loses the
// algorithm's words inside it too ("Left Input Delay" in Dual Delay). A value with no name is named by its
// heading and its place ("Early Ref Levels 2"), or, printed as the fine part of the value before it ("Time=
// 0.00 ms"), by that one's label and "Fine". For 1.02 the longest label is 25 letters.
//
// An entry whose values are words, not numbers with or without a unit, is a list: "Out-of-Phase" /
// "In-Phase", "1/32 note" .. "1/2 note", "A438" .. "A445". A word at one end of a run of numbers ("Off" before
// 001-100, "Inf:1" after the ratios) leaves it a number. Its names (the OS's text for each value from its
// least) are drawn at boot: each algorithm is drawn at a quarter, a half and three quarters of every
// entry's range too, and an entry with a word there, none but words, or 16 values or fewer is drawn whole.
// For 1.02: 27 lists of the 1034 settable entries before the modulators, 82 names, the longest 12.
// A list's names can depend on more than its algorithm (3.6 sec DDL 2U's DelaySet names the controllers
// as the system pages assign them), so a user of them draws them again as the unit stands.
//
// Control thread (allocates).
#pragma once
#include "pagereader.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dp2 {

struct CatalogEntry {
    enum Kind { Number, Choice, Meter };
    std::string label;           // the editor's name for it ("LFO Rate")
    Kind kind = Number;          // Choice: a list (names)
    bool settable = false;       // the OS takes a value for it (min..max)
    int min = 0, max = 0;
    int type = 0;                // its record's type byte
    std::vector<std::string> names;   // a list's: the OS's text for each value from min ("Out-of-Phase", "In-Phase")
    bool numbered = false;       // its label ends in its entry number: the OS's words alone left it like another
};
struct CatalogAlgorithm {
    bool ok = false;
    std::string name;            // as entry 0 shows it ("Hall Reverb")
    int last = -1;               // its last entry number
    int used = 0;                // its entries before the eight modulator entries a longer list ends with
                                 // (two modulators' source, destination and range: types 11 14 2 2 11 14 2 2)
    std::vector<CatalogEntry> entry;   // by entry number (0 = the algorithm)
};

class Catalog {
public:
    // Draw every algorithm's pages over a copy of `ram` (a 32 KB battery image, as Engine::battery() gives it).
    // Returns the entries drawn (about 1700 for 1.02).
    int build(PageReader& r, const uint8_t* ram) {
        algs_.assign(PageReader::kAlgorithms, CatalogAlgorithm());
        int drawn = 0;
        for (int a = 0; a < PageReader::kAlgorithms; a++) {
            r.load(ram);
            if (!r.use_algorithm(0, a)) continue;
            CatalogAlgorithm& A = algs_[size_t(a)];
            const PageReader::Unit un = r.unit(0);
            std::vector<PageReader::Field> f(size_t(un.last + 1));
            bool ok = true;
            for (int e = 0; e <= un.last; e++) ok = r.field(0, e, &f[size_t(e)]) && ok;
            drawn += un.last + 1;
            if (!ok) continue;
            A.ok = true;
            A.name = f[0].value;
            A.last = un.last;
            A.entry.assign(size_t(un.last + 1), CatalogEntry());
            // the values at the most the OS takes
            std::vector<std::string> most(size_t(un.last + 1));
            r.load(ram);
            r.use_algorithm(0, a, true);
            for (int e = 1; e <= un.last; e++) {
                PageReader::Field m;
                if (r.field(0, e, &m)) most[size_t(e)] = m.value;
            }
            A.used = un.last;
            static const int kMod[8] = {0x11, 0x14, 0x02, 0x02, 0x11, 0x14, 0x02, 0x02};
            if (un.last >= 9) {
                bool mod = true;
                for (int k = 0; k < 8; k++) mod = mod && f[size_t(un.last - 7 + k)].type == kMod[k];
                if (mod) A.used = un.last - 8;
            }
            labels(A, f);
            for (int e = 1; e <= un.last; e++) {
                CatalogEntry& c = A.entry[size_t(e)];
                const PageReader::Field& x = f[size_t(e)];
                int32_t lo, hi;
                bool wide, sign;
                c.type = x.type;
                c.settable = r.range(x.record, lo, hi, wide, sign);
                c.min = lo, c.max = hi;
                c.kind = x.read_only ? CatalogEntry::Meter : CatalogEntry::Number;
            }
            drawn += lists(r, ram, a, A, f, most);
        }
        return drawn;
    }
    // The most names a list has (12 for 1.02, Tempo Delay's Time).
    size_t longest_list() const {
        size_t n = 0;
        for (const auto& A : algs_)
            for (const auto& c : A.entry) n = std::max(n, c.names.size());
        return n;
    }

    // A value's text that is a number, with or without a unit: "2.15 sec", "-48dB LoShv", "16 K", "100.
    // sec", "1.5:1"; not "Off", "In-Phase", "1/16 note", "A440", "Inf:1".
    static bool number(const std::string& s) {
        size_t i = 0, n = s.size();
        auto digits = [&] {
            const size_t a = i;
            while (i < n && std::isdigit(static_cast<unsigned char>(s[i]))) i++;
            return i > a;
        };
        auto decimal = [&] {
            bool d = digits();
            if (i < n && s[i] == '.') i++, d = digits() || d;
            return d;
        };
        auto letters = [&] {
            const size_t a = i;
            while (i < n && (std::isalpha(static_cast<unsigned char>(s[i])) || s[i] == '%')) i++;
            return i > a;
        };
        if (i < n && (s[i] == '+' || s[i] == '-')) i++;
        if (!decimal()) return false;
        if (i < n && s[i] == ':') {   // a ratio
            i++;
            if (s.compare(i, 3, "Inf") == 0) i += 3;
            else if (!decimal()) return false;
        }
        if (i < n && s[i] == ' ') i++;
        letters();
        if (i < n && s[i] == ' ' && i + 1 < n) i++, letters();
        return i == n;
    }

private:
    static int at(const CatalogEntry& c, double q) { return c.min + int(std::lround(q * double(c.max - c.min))); }
    // Algorithm a's lists (see the top of the file); the draws it made.
    static int lists(PageReader& r, const uint8_t* ram, int a, CatalogAlgorithm& A, const std::vector<PageReader::Field>& f,
                     const std::vector<std::string>& most) {
        auto candidate = [&](const CatalogEntry& c) { return c.settable && c.kind != CatalogEntry::Meter; };
        static constexpr double kQ[3] = {0.25, 0.5, 0.75};
        std::vector<std::string> mid(size_t(3 * (A.used + 1)));
        int drawn = 0;
        for (int q = 0; q < 3; q++) {
            r.load(ram);
            r.use_algorithm(0, a);
            for (int e = 1; e <= A.used; e++)
                if (candidate(A.entry[size_t(e)])) r.use_value(0, e, at(A.entry[size_t(e)], kQ[q]));
            for (int e = 1; e <= A.used; e++) {
                PageReader::Field m;
                if (r.field(0, e, &m)) mid[size_t(3 * e + q)] = m.value;
                drawn++;
            }
        }
        for (int e = 1; e <= A.used; e++) {
            CatalogEntry& c = A.entry[size_t(e)];
            if (!candidate(c)) continue;
            int numbers = number(f[size_t(e)].value) + number(most[size_t(e)]);
            bool inside = false;   // a word between the ends
            for (int q = 0; q < 3; q++) {
                const int v = at(c, kQ[q]);
                const bool n = number(mid[size_t(3 * e + q)]);
                numbers += n;
                inside = inside || (!n && v != c.min && v != c.max);
            }
            if (numbers > 0 && !inside && c.max - c.min >= 16) continue;
            // drawn whole
            std::vector<std::string> names;
            r.load(ram);
            r.use_algorithm(0, a);
            numbers = 0, inside = false;
            for (int v = c.min; v <= c.max; v++) {
                PageReader::Field m;
                if (!r.use_value(0, e, v) || !r.field(0, e, &m)) {
                    names.clear();
                    break;
                }
                drawn++;
                names.push_back(m.value);
                const bool n = number(names.back());
                numbers += n;
                inside = inside || (!n && v != c.min && v != c.max);
            }
            if (!names.empty() && (numbers == 0 || inside)) c.names = names, c.kind = CatalogEntry::Choice;
        }
        return drawn;
    }

public:


    const CatalogAlgorithm* algorithm(int a) const {
        return a >= 0 && a < int(algs_.size()) && algs_[size_t(a)].ok ? &algs_[size_t(a)] : nullptr;
    }
    // The label of algorithm a's entry e, or "".
    std::string label(int a, int e) const {
        const CatalogAlgorithm* A = algorithm(a);
        return A && e >= 0 && e <= A->last ? A->entry[size_t(e)].label : std::string();
    }

    static std::vector<std::string> words(const std::string& s) {
        std::vector<std::string> w;
        std::string cur;
        for (char c : s + " ") {
            if (c != ' ') cur += c;
            else if (!cur.empty()) w.push_back(cur), cur.clear();
        }
        return w;
    }
    static std::string join(const std::vector<std::string>& w, size_t from = 0) {
        std::string o;
        for (size_t i = from; i < w.size(); i++) o += (o.empty() ? "" : " ") + w[i];
        return o;
    }

private:
    static bool has_digit(const std::string& s) {
        return std::any_of(s.begin(), s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
    }
    static std::string lower(std::string s) {
        for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }
    static bool digit_first(const std::string& w) { return !w.empty() && std::isdigit(static_cast<unsigned char>(w[0])); }

    // A heading word that is the algorithm's: it matches a word of the algorithm's name (the same; one the
    // start of the other, of three letters or more, "Exp" / "Expander"; five letters alike, "TempoDelay" /
    // "Tempo"; one spelled within the other from the same first letter, "Spkr" / "Speaker", "NLin" / "NonLin";
    // or, with a digit in it, its first letters, "8V" / "8 Voice"; or three letters alike, the shorter one of
    // four or five, "Roto" / "Rotating"). Only a name's parts count, apart from the whole hyphenated name.
    struct Own {
        std::vector<std::string> name, whole;
        static bool within(const std::string& a, const std::string& b) {   // a's letters in order in b
            size_t j = 0;
            for (size_t i = 0; i < b.size() && j < a.size(); i++)
                if (a[j] == b[i]) j++;
            return j == a.size();
        }
        bool operator()(const std::string& w) const {
            const std::string a = lower(w);
            for (const std::string& t : whole)
                if (a == t) return true;
            std::string initials;
            for (const std::string& t : name) initials += t[0];
            if (a.size() >= 2 && has_digit(a) && initials.find(a) != std::string::npos) return true;
            for (const std::string& t : name) {
                size_t n = 0;
                while (n < a.size() && n < t.size() && a[n] == t[n]) n++;
                if (n == a.size() && n == t.size()) return true;
                if (n >= 3 && (n == a.size() || n == t.size())) return true;
                if (n >= 5) return true;
                const size_t shorter = std::min(a.size(), t.size());
                if (n >= 3 && shorter >= 4 && n + 1 >= shorter) return true;
                if (a[0] == t[0] && std::min(a.size(), t.size()) >= 3 && (within(a, t) || within(t, a))) return true;
            }
            return false;
        }
    };

    // An entry's label in parts: its heading's words (those before `cut` are the algorithm's, left out), its
    // own name, and a number or "Fine".
    struct Parts {
        std::vector<std::string> head, own;
        size_t cut = 0;
        std::string keep;   // a heading word's part kept for a name that goes on from it ("Envelope")
        std::string tail;
        std::string text() const {
            std::vector<std::string> w;
            if (!keep.empty()) w.push_back(keep);
            w.insert(w.end(), head.begin() + long(std::min(cut, head.size())), head.end());
            w.insert(w.end(), own.begin(), own.end());
            return join(w) + tail;
        }
    };

    static void labels(CatalogAlgorithm& A, const std::vector<PageReader::Field>& f) {
        Own own;
        std::string nm = A.name;
        for (const auto& w : words(nm)) own.whole.push_back(lower(w));   // "de-esser" whole, and in parts
        for (char& c : nm) if (c == '-' || c == '/') c = ' ';
        for (const auto& w : words(nm)) own.name.push_back(lower(w));
        // The words that lead three or more of its pages (before the modulator entries): "Large" ("Large Plate"
        // in Plate-Chorus), "Amp", "EnvelopeFollower".
        std::map<std::string, int> leads;
        std::map<std::string, std::set<std::string>> after;   // the words after a leading word ("" for none)
        for (size_t e = 1; e < f.size() && int(e) <= A.used; e++) {
            if (f[e].on_page != 0) continue;
            const auto w = words(f[e].heading[0] ? f[e].heading : f[e].own);
            if (!w.empty() && (f[e].heading[0] || w.size() >= 2) && !(w.size() >= 2 && digit_first(w[1]))) {
                leads[w[0]]++;
                after[w[0]].insert(f[e].heading[0] && w.size() >= 2 ? w[1] : std::string());
            }
        }
        auto lead = [&](const std::string& w) {
            auto i = leads.find(w);
            return i != leads.end() && i->second >= 3;
        };
        // The algorithm's words leading a heading or name: words of its name, not before a number, and a leading
        // word that heads a part of it (it stands alone or before different words: "Amp", "PitchShifter") or
        // goes before another of the algorithm's words ("Large Plate"), but not one word of a name that always
        // goes with the next ("Level Detector").
        auto run = [&](const std::vector<std::string>& w, size_t keep) {
            size_t i = 0;
            auto named = [&](size_t k) { return own(w[k]) && !(k + 1 < w.size() && digit_first(w[k + 1])); };
            auto heads = [&](size_t k) {
                if (!lead(w[k])) return false;
                const std::set<std::string>& a = after[w[k]];
                return a.size() >= 2 || a.count(std::string()) || k + 1 == w.size() || named(k + 1) || lead(w[k + 1]);
            };
            while (i + keep < w.size() && (named(i) || heads(i))) i++;
            return i;
        };
        std::vector<Parts> P(f.size());
        for (size_t e = 1; e < f.size(); e++) {
            const PageReader::Field& x = f[e];
            Parts& p = P[e];
            std::string head = x.heading;
            while (!head.empty() && (head.back() == '=' || head.back() == ' ')) head.pop_back();
            p.head = words(head);
            int from = 1;   // "Env Levels (1-5)": its values numbered from 1
            if (!p.head.empty() && p.head.back().size() >= 5 && p.head.back().front() == '(' && p.head.back().back() == ')') {
                from = std::max(1, std::atoi(p.head.back().c_str() + 1));
                p.head.pop_back();
            }
            p.cut = run(p.head, 0);
            auto ow = words(x.own);
            ow.erase(ow.begin(), ow.begin() + long(run(ow, 1)));   // "Hall Diffusn1"
            p.own = ow;
            if (ow.empty() && !x.joined) {   // a value with no name: its heading, numbered when the page has more
                int unnamed = 0, place = 0;
                for (size_t k = size_t(x.page_first); k < f.size() && int(k) < x.page_first + x.of; k++)
                    if (!f[k].own[0] && !f[k].joined) {
                        if (k == e) place = unnamed;
                        unnamed++;
                    }
                if (p.cut == p.head.size()) p.cut = 0;
                if (unnamed > 1) p.tail = " " + std::to_string(from + place);
            } else if (!ow.empty() && p.cut == p.head.size() && p.cut > 0 &&
                       std::islower(static_cast<unsigned char>(ow[0][0]))) {
                // "EnvelopeFollower|to Pre VCF": a name that goes on from the heading keeps the heading's word
                // (its first part: "Envelope")
                const std::string& d = p.head[p.cut - 1];
                size_t n = 1;
                while (n < d.size() && !std::isupper(static_cast<unsigned char>(d[n]))) n++;
                p.keep = d.substr(0, n);
            }
        }
        // the fine part of the value before: that one's label and "Fine"
        auto fine = [&] {
            for (size_t e = 2; e < f.size(); e++)
                if (f[e].joined) {
                    const std::string tail = P[e - 1].tail + " Fine";
                    P[e] = P[e - 1];
                    P[e].tail = tail;
                }
        };
        fine();
        // named alike: the algorithm's words put back, nearest first, until they differ; then the entry number
        for (int round = 0; round < 8; round++) {
            std::map<std::string, int> seen;
            for (size_t e = 1; e < f.size(); e++) seen[P[e].text()]++;
            bool more = false;
            for (size_t e = 1; e < f.size(); e++)
                if (!f[e].joined && seen[P[e].text()] > 1 && P[e].cut > 0) P[e].cut--, P[e].keep.clear(), more = true;
            fine();
            if (!more) break;
        }
        // A heading whose labels run long loses the algorithm's words inside it, where all stay unlike ("Left
        // Input Delay" in Dual Delay: "Left Input Time"; "Noise Gate" in Ducker / Gate is short enough to keep).
        auto alike = [&] {
            std::map<std::string, int> n;
            for (size_t e = 1; e < f.size(); e++)
                if (++n[P[e].text()] > 1) return true;
            return false;
        };
        for (size_t e = 1; e < f.size(); e++) {
            if (f[e].joined || P[e].head.empty()) continue;
            const std::vector<std::string> h = P[e].head;
            std::vector<size_t> group;
            size_t longest = 0;
            for (size_t k = 1; k < f.size(); k++)
                if (!f[k].joined && P[k].head == h && P[k].cut == P[e].cut) {
                    group.push_back(k);
                    longest = std::max(longest, P[k].text().size());
                    if (k + 1 < f.size() && f[k + 1].joined) longest = std::max(longest, P[k].text().size() + 5);
                }
            if (longest <= kLong) continue;
            std::vector<std::string> shorter(h.begin(), h.begin() + long(P[e].cut));
            for (size_t i = P[e].cut; i < h.size(); i++)
                if (!own(h[i]) || (i + 1 < h.size() && digit_first(h[i + 1]))) shorter.push_back(h[i]);
            if (shorter.size() == h.size()) continue;
            const std::vector<Parts> before = P;
            for (size_t k : group) P[k].head = shorter;
            fine();
            if (alike()) P = before;
        }
        std::map<std::string, int> seen;
        for (size_t e = 1; e < f.size(); e++) seen[P[e].text()]++;
        for (size_t e = 1; e < f.size(); e++) {
            A.entry[e].label = P[e].text();
            if (seen[A.entry[e].label] > 1) A.entry[e].label += " " + std::to_string(e), A.entry[e].numbered = true;
        }
    }
    static constexpr size_t kLong = 20;

    std::vector<CatalogAlgorithm> algs_;
};

}  // namespace dp2
