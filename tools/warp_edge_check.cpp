// SPDX-License-Identifier: MPL-2.0
// Conservative degradation checks for DESIGN 7.2 anchor planning (item 6).
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {
bool near(double a, double b, double e = 1e-9) { return std::fabs(a - b) <= e; }
bool has_warning(const gas::WarpPlan& p, const std::string& text) {
    for (const auto& w : p.warnings) if (w.find(text) != std::string::npos) return true;
    return false;
}
void dump(const char* name, const gas::WarpPlan& p) {
    std::cout << name << " D=[";
    for (size_t i = 0; i < p.output.size(); ++i) std::cout << (i ? "," : "") << p.output[i];
    std::cout << "] S=[";
    for (size_t i = 0; i < p.source.size(); ++i) std::cout << (i ? "," : "") << p.source[i];
    std::cout << "] monotone=" << gas::monotone(p.output) << "/" << gas::monotone(p.source)
              << " warnings=" << p.warnings.size() << '\n';
    for (const auto& w : p.warnings) std::cout << "  warning: " << w << '\n';
}
} // namespace

int main() {
    bool ok = true;
    {
        std::vector<float> audio(6000);
        for (int i = 1200; i < 1800; ++i) audio[i] = (i % 2) ? .04f : -.04f;
        for (int i = 1920; i < 2500; ++i) audio[i] = .08f;
        ok &= gas::quiet_before_burst(audio, .034278, .080);
        audio[10] = .10f;
        ok &= !gas::quiet_before_burst(audio, .034278, .080);
        std::fill(audio.begin(), audio.end(), 0.f);
        ok &= !gas::quiet_before_burst(audio, .034278, .080);
        gas::WarpGroup g{.045722, .125722, .045722, true, "zh ong"};
        g.padded_onset = true;
        g.quiet_prefix = .034278;
        auto p = gas::plan_local_warp({&g, 1}, 1., 1.);
        ok &= p.warnings.empty() && near(gas::map_time(p, 0), .08) &&
              near(gas::map_time(p, g.beat), g.vowel) && p.rows.front().starts_at_layout_edge;
        auto rejects = [&](gas::WarpGroup item, double alpha=1.) {
            try { (void)gas::plan_local_warp({&item, 1}, 1., 1., alpha); }
            catch (const std::invalid_argument&) { return true; }
            return false;
        };
        ok &= rejects(g, 1.1);
        auto x = g; x.target_c = 0.; ok &= rejects(x);
        x = g; x.padded_onset = false; ok &= rejects(x);
        x = g; x.vowel += .01; ok &= rejects(x);
        x = g; x.quiet_prefix = .05; x.vowel = .141444; ok &= rejects(x);
        g.quiet_prefix = 0.;
        ok &= has_warning(gas::plan_local_warp({&g, 1}, 1., 1.), "short_consonant_conflict");
    }
    {
        std::vector<float> audio(12000, .1f);
        ok &= !gas::vowel_attack_lead(audio, .3);
        const int center = 7200 - 840;
        std::fill(audio.begin()+center-240, audio.begin()+center+240, .02f);
        auto span = gas::vowel_attack_lead(audio, .3);
        ok &= span && near(*span, .035);
        std::fill(audio.begin()+center, audio.end(), .001f);
        ok &= !gas::vowel_attack_lead(audio, .3);
        const gas::WarpGroup repeated[]{{.1,.1,.1,true,"a"}, {.3,.3,.3,true,"a"}};
        const auto p = gas::plan_local_warp(repeated, 1., 1.);
        ok &= has_warning(p, "repeat_risk") && p.rows.back().repeat_risk;
    }
    {
        const gas::WarpGroup gs[] = {{0.10, 0.10, 0.20, true}};
        const auto p = gas::plan_local_warp(gs, 1.0, 1.0);
        dump("zero_onset", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source) && p.output.size() == 3
              && p.warnings.empty() && !p.rows[0].consonant_anchor && p.rows[0].vowel_anchor
              && near(p.output[1], 0.20) && near(p.source[1], 0.10);
    }
    {
        const gas::WarpGroup gs[] = {{-0.05, 0.03, 0.10, true}};
        const auto p = gas::plan_local_warp(gs, 1.0, 1.0);
        dump("negative_leading", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source)
              && has_warning(p, "unreliable_consonant_anchor") && p.output.size() == 3
              && near(p.output[1], 0.10) && near(p.source[1], 0.03);
    }
    {
        const gas::WarpGroup gs[] = {{0.02, 0.27, 0.10, true}};
        const auto p = gas::plan_local_warp(gs, 1.0, 1.0);
        dump("short_consonant_conflict", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source)
              && has_warning(p, "compress_consonant") && p.output.size() == 4
              && p.rows[0].consonant_anchor && near(p.rows[0].target_consonant, 0.08)
              && near(p.rows[0].output_consonant, 0.02) && near(p.rows[0].vowel, 0.27);
    }
    {
        const gas::WarpGroup gs[] = {{0.20, 0.30, 0.40, true}, {0.80, 0.90, 1.20, true}};
        const auto p = gas::plan_local_warp(gs, 2.0, 2.0);
        dump("consecutive_rest_gap", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source) && p.warnings.empty()
              && p.output.size() == 6 && near(p.output[3], 1.10) && near(p.source[3], 0.80)
              && near(p.output[4], 1.20) && near(p.source[4], 0.90);
    }
    {
        const gas::WarpGroup gs[] = {{0.10, 0.20, 0.30, false}, {0.40, 0.50, 0.60, true}};
        const auto p = gas::plan_local_warp(gs, 1.0, 1.0);
        dump("missing_vowel", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source)
              && has_warning(p, "no_vowel_span") && p.rows[0].skipped && !p.rows[1].skipped
              && p.output.size() == 4 && p.source.size() == 4 && near(p.output[1], 0.50);
    }
    {
        const gas::WarpGroup gs[] = {{0.10, 0.20, 0.50, true}, {0.15, 0.30, 0.50, true}};
        const auto p = gas::plan_local_warp(gs, 1.0, 1.0);
        dump("nonmonotone_group_skipped", p);
        ok &= gas::monotone(p.output) && gas::monotone(p.source)
              && has_warning(p, "unreliable_consonant_anchor") && has_warning(p, "beat_anchor_nonmonotone")
              && p.output.size() == 4 && p.rows[1].vowel_anchor == false;
    }
    {
        const gas::WarpGroup gs[] = {{0.10, 0.20, 0.30, true}};
        try {
            (void)gas::plan_local_warp(gs, 1.0, 1.0, 0.0);
            ok = false;
        } catch (const std::invalid_argument&) {}
    }
    {
        gas::WarpGroup head{0.032049, 0.072049, 0.032049, true, "d ao"};
        head.padded_onset = true;
        const gas::WarpGroup gs[] = {head, {0.232049, 0.292049, 0.23878, true, "y v"}};
        const auto p = gas::plan_local_warp(gs, .752, .753);
        dump("padded_first_onset", p);
        ok &= p.warnings.empty() && p.rows[0].starts_at_layout_edge &&
              p.rows[0].consonant_anchor && p.rows[0].vowel_anchor &&
              gas::monotone(p.output) && gas::monotone(p.source) &&
              near(gas::map_time(p, 0.), head.consonant) &&
              near(gas::map_time(p, head.beat), head.vowel) &&
              near(p.rows[1].output_consonant, .17878) && near(p.rows[1].beat, .23878);
        auto strict = [&](gas::WarpGroup g, double alpha = 1.) {
            const auto q = gas::plan_local_warp({&g, 1}, 1., 1., alpha);
            return !q.rows[0].starts_at_layout_edge && has_warning(q, "short_consonant_conflict");
        };
        auto g = head; g.padded_onset = false;
        ok &= strict(g) && strict(head, 1.1);
        g = head; g.vowel += .01;
        ok &= strict(g);
        g = head; g.consonant += .001;
        ok &= strict(g);
        g = head; g.preutter_delta_ms = 1.;
        ok &= strict(g);
        g = head; g.paired_preutter_ms = 40.;
        ok &= strict(g);
        const gas::WarpGroup middle[] = {{.005, .008, .01, true}, head};
        ok &= has_warning(gas::plan_local_warp(middle, 1., 1.), "short_consonant_conflict");
    }
    {
        gas::WarpGroup head{.0197, .0997, .0197, true, "t i"};
        head.shortened_oto_ms = 89.347;
        const auto p = gas::plan_local_warp({&head, 1}, 1., 1.);
        dump("shortened_initial_oto", p);
        ok &= p.warnings.empty() && p.rows[0].starts_at_layout_edge &&
              near(gas::map_time(p, 0), .0197) && near(gas::map_time(p, .0197), .0997);
        auto rejects = [&](gas::WarpGroup g, double alpha = 1.) {
            try { (void)gas::plan_local_warp({&g, 1}, 1., 1., alpha); }
            catch (const std::invalid_argument&) { return true; }
            return false;
        };
        auto g = head; g.shortened_oto_ms = 60.; ok &= rejects(g);
        g = head; g.beat = g.consonant = .01; ok &= rejects(g);
        g = head; g.consonant += .001; ok &= rejects(g);
        g = head; g.target_c = .003; ok &= rejects(g);
        g = head; g.padded_onset = true; ok &= rejects(g);
        g = head; g.paired_preutter_ms = 14.; ok &= rejects(g);
        ok &= rejects(head, .95);
    }
    {
        gas::WarpGroup pair{.40, .55, .60, true, "h ao"};
        pair.target_c = .53;
        const gas::WarpGroup prev{.05, .15, .25, true, "n i"};
        for (double alpha : {.5, 1., 1.5}) {
            const gas::WarpGroup groups[]{prev, pair};
            const auto p = gas::plan_local_warp(groups, 1., 1., alpha);
            dump("independent_C_V", p);
            ok &= p.warnings.empty() && gas::monotone(p.output) && gas::monotone(p.source) &&
                  p.rows[1].consonant_anchor && p.rows[1].vowel_anchor &&
                  near(gas::map_time(p, .53), .40) && near(gas::map_time(p, .60), .55) &&
                  near(p.rows[1].target_consonant, .07);
        }
        auto rejects = [&](gas::WarpGroup g) {
            const gas::WarpGroup groups[]{prev, g};
            try { (void)gas::plan_local_warp(groups, 1., 1.); }
            catch (const std::invalid_argument&) { return true; }
            return false;
        };
        for (double invalid : {-.01, .25, .60, .70}) {
            auto g = pair;
            g.target_c = invalid;
            ok &= rejects(g);
        }
        auto g = pair; g.consonant = .15; ok &= rejects(g);
        g = pair; g.vowel = g.consonant; ok &= rejects(g);
        g = pair; g.has_vowel = false; ok &= rejects(g);
        g = pair; g.preutter_delta_ms = 8; ok &= rejects(g);
        g = pair; g.paired_preutter_ms = 90; ok &= rejects(g);
        g = pair; g.target_c = g.consonant = 0;
        const auto p = gas::plan_local_warp({&g, 1}, 1., 1.);
        ok &= p.warnings.empty() && p.rows[0].consonant_anchor && p.output.size() == 3 &&
              gas::monotone(p.output) && gas::monotone(p.source) && near(gas::map_time(p, .60), .55);
    }
    for (double delta : {-8., 8.}) {
        const gas::WarpGroup gs[] = {{0.10, 0.20, 0.30, true, "h ao", delta}};
        const auto p = gas::plan_local_warp(gs, 1., 1., 0.75);
        dump("manual_preutter", p);
        ok &= p.warnings.empty() && p.rows[0].consonant_anchor && p.rows[0].vowel_anchor &&
              near(p.output[1], 0.225 - delta / 1000.) && near(p.output[2], 0.30) &&
              near(p.source[1], 0.10) && near(p.source[2], 0.20);
    }
    {
        const gas::WarpGroup gs[] = {{0.1, 0.27, 0.3, true, "c i0", 34., 131.64}};
        const auto p = gas::plan_local_warp(gs, 1., 1., 0.75);
        dump("paired_preutter", p);
        ok &= p.warnings.empty() && near(p.output[1], 0.16836) && near(p.output[2], 0.3);
    }
    for (auto g : {gas::WarpGroup{0.1, 0.1, 0.3, true, "a", 8.},
                   gas::WarpGroup{0.1, 0.2, 0.3, true, "h ao", -100.}}) {
        try {
            (void)gas::plan_local_warp({&g, 1}, 1., 1.);
            ok = false;
        } catch (const std::invalid_argument&) {}
    }
    std::cout << (ok ? "warp_edge_check=PASS" : "warp_edge_check=FAIL") << '\n';
    return ok ? 0 : 1;
}
