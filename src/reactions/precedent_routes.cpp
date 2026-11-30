// Organic Synthesis Planner - multi-step routes from ORD precedents
// (OSP-RXN-02).
// SPDX-License-Identifier: Apache-2.0
#include "reactions/osp/precedent_routes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_map>
#include <utility>

#include "core/rdkit_adapter.hpp"

namespace osp {

namespace {

// Retro-templates: "product pattern >> precursors" (RDKit reaction SMARTS,
// one reactant template). `evidence` lists forward (formed, consumed) group
// sets; ORD reactions containing any of them count as evidence.
struct TemplateDef {
    const char* id;
    const char* name;
    const char* smarts;
    std::vector<std::pair<std::vector<const char*>, std::vector<const char*>>> evidence;
};

// Amine nitrogen that is not part of an amide/sulfonamide/urea and carries no
// heteroatom substituent.
#define OSP_AMINE_N "NX3;!$(N-[C,S]=[O,S,N]);!$(N[!#6;!#1])"

const std::vector<TemplateDef>& template_defs() {
    static const std::vector<TemplateDef> defs = {
        {"amide-acid", "amide coupling (acid + amine)",
         "[#6:4][C:1](=[O:2])!@[NX3;!$(N[!#6;!#1]):3]>>[#6:4][C:1](=[O:2])O.[N:3]",
         {{{"amide"}, {"carboxylic_acid"}}}},
        {"amide-acyl-chloride", "amide from acyl chloride + amine",
         "[#6:4][C:1](=[O:2])!@[NX3;!$(N[!#6;!#1]):3]>>[#6:4][C:1](=[O:2])Cl.[N:3]",
         {{{"amide"}, {"acyl_halide"}}}},
        {"suzuki", "Suzuki coupling (aryl bromide + boronic acid)",
         "[c:1]-!@[c:2]>>[c:1]Br.[c:2]B(O)O", {{{"biaryl"}, {"boronic"}}}},
        {"nitro-reduction", "nitro reduction to aniline",
         "[c:1][NX3;H2:2]>>[c:1][N+:2](=O)[O-]", {{{"aniline"}, {"nitro"}}}},
        {"snar-azine", "SNAr amination of a chloro-azine",
         "[n:4]:[c:1]-!@[" OSP_AMINE_N ";H0,H1:2]>>[n:4]:[c:1]Cl.[N:2]",
         {{{"aniline"}, {"aryl_chloride"}}}},
        {"buchwald", "Buchwald-Hartwig amination (aryl bromide + amine)",
         "[c:1]-!@[" OSP_AMINE_N ";H0,H1;!$(N(-a)-a):2]>>[c:1]Br.[N:2]",
         {{{"aniline"}, {"aryl_bromide"}}}},
        {"reductive-amination", "reductive amination (carbonyl + amine)",
         "[CX4;H1,H2;!$(C[!#6;!#1;!N]):1]-!@[" OSP_AMINE_N ":2]>>[C:1]=O.[N:2]",
         {{{"secondary_amine"}, {"aldehyde"}},
          {{"tertiary_amine"}, {"aldehyde"}},
          {{"secondary_amine"}, {"ketone"}},
          {{"tertiary_amine"}, {"ketone"}}}},
        {"n-alkylation", "N-alkylation with an alkyl bromide",
         "[CX4;H2;!$(C[!#6;!#1;!N]):1]-!@[" OSP_AMINE_N ":2]>>[C:1]Br.[N:2]",
         {{{"secondary_amine"}, {"alkyl_bromide"}}, {{"tertiary_amine"}, {"alkyl_bromide"}}}},
        {"sulfonamide", "sulfonamide from sulfonyl chloride + amine",
         "[#6:5][S:1](=[O:2])(=[O:3])-!@[NX3:4]>>[#6:5][S:1](=[O:2])(=[O:3])Cl.[N:4]",
         {{{"sulfonamide"}, {"sulfonyl_halide"}}}},
        {"urea-isocyanate", "urea from isocyanate + amine",
         "[NX3;H1;!$(N[!#6;!#1]):1]-!@[C:3](=[O:4])-!@[NX3;!$(N[!#6;!#1]):2]>>"
         "[N:1]=[C:3]=[O:4].[N:2]",
         {{{"urea"}, {"isocyanate"}}}},
        {"ester-acid-alcohol", "esterification (acid + alcohol)",
         "[#6:4][C:1](=[O:2])!@[O:3][CX4:5]>>[#6:4][C:1](=[O:2])O.[O:3][C:5]",
         {{{"ester"}, {"carboxylic_acid"}}}},
        {"ester-hydrolysis", "ester hydrolysis (from the methyl ester)",
         "[#6:4][C:1](=[O:2])[OX2H1:3]>>[#6:4][C:1](=[O:2])[O:3]C",
         {{{"carboxylic_acid"}, {"ester"}}}},
        {"aryl-ether", "O-alkylation of a phenol",
         "[c:3][O:1]-!@[CX4;H2,H3:2]>>[c:3][O:1].[C:2]Br", {{{"ether"}, {"phenol"}}}},
        {"carbonyl-reduction", "carbonyl reduction to an alcohol",
         "[CX4;H1,H2;!$(C([OH])[!#6;!#1]):1][OX2H1:2]>>[C:1]=[O:2]",
         {{{"alcohol"}, {"ketone"}}, {{"alcohol"}, {"aldehyde"}}}},
        {"ester-reduction", "ester reduction to a primary alcohol",
         "[CX4;H2;!$(C([OH])[!#6;!#1]):1]([#6:3])[OX2H1:2]>>[#6:3][C:1](=[O:2])OC",
         {{{"alcohol"}, {"ester"}}}},
        {"alcohol-oxidation", "alcohol oxidation to an aldehyde",
         "[#6:3][CX3;H1:1]=[O:2]>>[#6:3][C:1]-[O:2]", {{{"aldehyde"}, {"alcohol"}}}},
    };
    return defs;
}

#undef OSP_AMINE_N

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::vector<std::string> split_dot(const std::string& s) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= s.size()) {
        const std::size_t dot = s.find('.', at);
        const std::size_t end = dot == std::string::npos ? s.size() : dot;
        if (end > at) out.push_back(s.substr(at, end - at));
        if (dot == std::string::npos) break;
        at = dot + 1;
    }
    return out;
}

std::string fmt0(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.0f", v);
    return buf;
}

std::string fmt2(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", v);
    return buf;
}

std::string thousands(std::int64_t v) {
    std::string s = std::to_string(v);
    for (int i = static_cast<int>(s.size()) - 3; i > (v < 0 ? 1 : 0); i -= 3)
        s.insert(static_cast<std::size_t>(i), ",");
    return s;
}

struct Candidate {
    int step{0};
    double cost{0.0};
};

struct MolInfo {
    bool expanded{false};
    bool building_block{false};
    bool small{false};
    MoleculeUsage usage;
    int heavy{0};
    std::vector<Candidate> candidates;
};

struct State {
    std::vector<int> steps;
    std::vector<std::pair<std::string, int>> open;  // molecule, depth
    std::vector<std::string> made;
    double g{0.0};
    double f{0.0};
};

class Searcher {
  public:
    Searcher(const ReactionDb& db, const PrecedentRouteOptions& o) : db_(db), o_(o) {
        rdkit_ = rdkit_adapter_built();
        if (o_.use_templates && rdkit_) {
            for (auto& t : retro_templates(db_))
                if (t.evidence.n_reactions >= o_.template_min_evidence) templates_.push_back(t);
        }
    }

    bool templates_available() const { return !templates_.empty(); }

    MolInfo& info(const std::string& smiles) {
        auto [it, inserted] = mols_.try_emplace(smiles);
        MolInfo& mi = it->second;
        if (inserted) {
            mi.heavy = smiles_heavy_atom_count(smiles);
            mi.small = mi.heavy <= o_.small_molecule_heavy_atoms;
            if (auto u = db_.molecule_usage(smiles)) mi.usage = *u;
            mi.building_block = mi.small || mi.usage.n_reactant >= o_.building_block_min_uses;
        }
        return mi;
    }

    void expand(const std::string& m, MolInfo& mi) {
        mi.expanded = true;
        std::set<std::vector<std::string>> seen;
        std::vector<Candidate> lit;
        for (auto& rec : db_.by_product(m, 40)) {
            std::vector<std::string> pre;
            for (auto& p : split_dot(rec.reactants))
                if (p != m) pre.push_back(p);
            if (pre.empty()) continue;
            std::sort(pre.begin(), pre.end());
            pre.erase(std::unique(pre.begin(), pre.end()), pre.end());
            if (!seen.insert(pre).second) continue;  // by_product is best-yield first
            RouteStep st;
            st.kind = RouteStepKind::Literature;
            st.product = m;
            st.precursors = pre;
            const double y = rec.yield ? std::clamp(*rec.yield / 100.0, 0.05, 1.0) : 0.6;
            st.confidence = 0.95 * y;
            st.precedent = std::move(rec);
            pool_.push_back(std::move(st));
            lit.push_back({static_cast<int>(pool_.size()) - 1, -std::log(pool_.back().confidence)});
        }
        std::stable_sort(lit.begin(), lit.end(),
                         [](const Candidate& a, const Candidate& b) { return a.cost < b.cost; });
        if (lit.size() > o_.literature_per_molecule) lit.resize(o_.literature_per_molecule);
        mi.candidates = lit;

        for (const auto& t : templates_) {
            const auto outs = rdkit_run_reaction(m, t.smarts, o_.template_outcomes);
            if (!outs) continue;
            for (const auto& out : *outs) {
                std::vector<std::string> pre;
                for (auto& p : out)
                    if (p != m) pre.push_back(p);
                if (pre.empty()) continue;
                std::sort(pre.begin(), pre.end());
                pre.erase(std::unique(pre.begin(), pre.end()), pre.end());
                if (!seen.insert(pre).second) continue;
                int known = 0;
                for (auto& p : pre) {
                    const MolInfo& pi = info(p);
                    if (pi.small || pi.usage.n_reactant + pi.usage.n_product > 0) ++known;
                }
                const double median =
                    t.evidence.median_yield ? *t.evidence.median_yield / 100.0 : 0.6;
                const double support =
                    std::min(1.0, std::log10(1.0 + static_cast<double>(t.evidence.n_reactions)) / 4.0);
                const double known_frac = static_cast<double>(known) / static_cast<double>(pre.size());
                RouteStep st;
                st.kind = RouteStepKind::Template;
                st.product = m;
                st.precursors = pre;
                st.template_id = t.id;
                st.template_name = t.name;
                st.evidence = t.evidence;
                st.confidence = std::clamp(0.45 * median * support * (1.0 + 0.4 * known_frac), 0.01, 0.7);
                pool_.push_back(std::move(st));
                mi.candidates.push_back(
                    {static_cast<int>(pool_.size()) - 1, -std::log(pool_.back().confidence)});
            }
        }
        std::stable_sort(mi.candidates.begin(), mi.candidates.end(),
                         [](const Candidate& a, const Candidate& b) { return a.cost < b.cost; });
    }

    PrecedentRouteResult run(const std::string& target, const std::atomic<bool>* cancel) {
        const auto t0 = std::chrono::steady_clock::now();
        PrecedentRouteResult res;
        res.target = target;
        res.templates_available = templates_available();
        res.molecule_index = db_.has_molecule_index();
        res.target_usage = db_.molecule_usage(target);

        auto cmp = [](const std::shared_ptr<State>& a, const std::shared_ptr<State>& b) {
            return a->f > b->f;
        };
        std::priority_queue<std::shared_ptr<State>, std::vector<std::shared_ptr<State>>, decltype(cmp)>
            queue(cmp);
        auto start = std::make_shared<State>();
        start->open.emplace_back(target, 0);
        start->f = kOpenCost;
        queue.push(start);

        std::vector<std::shared_ptr<State>> complete, partial;
        std::set<std::vector<int>> signatures;
        auto signature = [](const State& s) {
            std::vector<int> v = s.steps;
            std::sort(v.begin(), v.end());
            return v;
        };

        while (!queue.empty()) {
            if (complete.size() >= o_.max_routes) break;
            if (res.expansions >= o_.max_expansions || ms_since(t0) > o_.time_limit_ms ||
                (cancel && cancel->load())) {
                res.stopped_early = true;
                break;
            }
            auto s = queue.top();
            queue.pop();
            if (s->open.empty()) {
                if (signatures.insert(signature(*s)).second) complete.push_back(s);
                continue;
            }
            // Expand the most complex open molecule first.
            std::size_t pick = 0;
            for (std::size_t i = 1; i < s->open.size(); ++i) {
                const int hi = info(s->open[i].first).heavy, hp = info(s->open[pick].first).heavy;
                if (hi > hp || (hi == hp && s->open[i].second < s->open[pick].second)) pick = i;
            }
            const auto [m, depth] = s->open[pick];
            if (depth >= o_.max_depth) {
                partial.push_back(s);
                continue;
            }
            MolInfo& mi = info(m);
            if (!mi.expanded) {
                expand(m, mi);
                ++res.molecules_expanded;
            }
            ++res.expansions;
            if (mi.candidates.empty()) {
                partial.push_back(s);
                continue;
            }
            for (const Candidate& c : mi.candidates) {
                const RouteStep& st = pool_[static_cast<std::size_t>(c.step)];
                bool cycle = false;
                for (const auto& p : st.precursors)
                    if (p == target || p == m ||
                        std::find(s->made.begin(), s->made.end(), p) != s->made.end())
                        cycle = true;
                if (cycle) continue;
                auto n = std::make_shared<State>(*s);
                n->open.erase(n->open.begin() + static_cast<std::ptrdiff_t>(pick));
                n->made.push_back(m);
                n->steps.push_back(c.step);
                for (const auto& p : st.precursors) {
                    if (info(p).building_block) continue;
                    const bool already = std::any_of(n->open.begin(), n->open.end(),
                                                     [&](const auto& o) { return o.first == p; });
                    if (!already) n->open.emplace_back(p, depth + 1);
                }
                n->g += c.cost;
                n->f = n->g + kOpenCost * static_cast<double>(n->open.size());
                queue.push(std::move(n));
            }
        }

        for (auto& s : complete) res.routes.push_back(assemble(*s, target));
        std::sort(res.routes.begin(), res.routes.end(),
                  [](const PrecedentRoute& a, const PrecedentRoute& b) { return a.score > b.score; });
        if (res.routes.size() < o_.max_routes) {
            // Best incomplete routes: fewest unsolved molecules, then score.
            while (!queue.empty() && partial.size() < 200) {
                if (!queue.top()->steps.empty()) partial.push_back(queue.top());
                queue.pop();
            }
            std::vector<PrecedentRoute> part;
            for (auto& s : partial) {
                if (s->steps.empty() || !signatures.insert(signature(*s)).second) continue;
                part.push_back(assemble(*s, target));
            }
            std::sort(part.begin(), part.end(), [](const PrecedentRoute& a, const PrecedentRoute& b) {
                if (a.unsolved.size() != b.unsolved.size()) return a.unsolved.size() < b.unsolved.size();
                return a.score > b.score;
            });
            const std::size_t room = std::min<std::size_t>(3, o_.max_routes - res.routes.size());
            for (std::size_t i = 0; i < part.size() && i < room; ++i) res.routes.push_back(part[i]);
        }
        res.milliseconds = ms_since(t0);
        return res;
    }

  private:
    static constexpr double kOpenCost = 0.35;

    PrecedentRoute assemble(const State& s, const std::string& target) {
        PrecedentRoute r;
        std::map<std::string, int> depth{{target, 0}};
        std::set<std::string> produced;
        for (int idx : s.steps) {
            RouteStep st = pool_[static_cast<std::size_t>(idx)];
            const auto it = depth.find(st.product);
            st.depth = (it == depth.end() ? 0 : it->second) + 1;
            for (const auto& p : st.precursors) depth.try_emplace(p, st.depth);
            produced.insert(st.product);
            r.longest_linear = std::max(r.longest_linear, st.depth);
            (st.kind == RouteStepKind::Literature ? r.literature_steps : r.template_steps)++;
            r.steps.push_back(std::move(st));
        }
        std::stable_sort(r.steps.begin(), r.steps.end(),
                         [](const RouteStep& a, const RouteStep& b) { return a.depth > b.depth; });
        std::set<std::string> open;
        for (const auto& o : s.open) {
            open.insert(o.first);
            r.unsolved.push_back(o.first);
        }
        std::set<std::string> listed;
        for (const auto& st : r.steps)
            for (const auto& p : st.precursors) {
                if (produced.count(p) || open.count(p) || !listed.insert(p).second) continue;
                const MolInfo& mi = info(p);
                r.starting_materials.push_back({p, mi.usage, mi.small && mi.usage.n_reactant <
                                                                 o_.building_block_min_uses});
            }
        r.complete = s.open.empty();
        r.score = std::exp(-s.g);
        return r;
    }

    const ReactionDb& db_;
    const PrecedentRouteOptions& o_;
    bool rdkit_{false};
    std::vector<RetroTemplateInfo> templates_;
    std::unordered_map<std::string, MolInfo> mols_;
    std::vector<RouteStep> pool_;
};

}  // namespace

std::vector<RetroTemplateInfo> retro_templates(const ReactionDb& db) {
    std::vector<RetroTemplateInfo> out;
    for (const auto& d : template_defs()) {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> pairs;
        for (const auto& [gain, loss] : d.evidence) {
            std::uint64_t g = 0, l = 0;
            bool ok = true;
            for (const char* n : gain) {
                if (auto b = db.group_bit(n)) g |= std::uint64_t{1} << *b;
                else ok = false;
            }
            for (const char* n : loss) {
                if (auto b = db.group_bit(n)) l |= std::uint64_t{1} << *b;
                else ok = false;
            }
            if (ok) pairs.emplace_back(g, l);
        }
        RetroTemplateInfo t;
        t.id = d.id;
        t.name = d.name;
        t.smarts = d.smarts;
        if (!pairs.empty()) {
            t.change = db.describe_change(pairs.front().first, pairs.front().second);
            t.evidence = db.change_evidence(pairs);
        }
        out.push_back(std::move(t));
    }
    return out;
}

PrecedentRouteResult search_precedent_routes(const ReactionDb& db, std::string_view smiles,
                                             const PrecedentRouteOptions& options,
                                             const std::atomic<bool>* cancel) {
    std::string target;
    bool parsed = false;
    if (auto c = rdkit_canonical_smiles(smiles)) {
        target = *c;
        parsed = true;
    } else if (!rdkit_adapter_built()) {
        target = std::string(smiles);  // assume the caller passed canonical SMILES
        while (!target.empty() && (target.back() == ' ' || target.back() == '\n')) target.pop_back();
        while (!target.empty() && target.front() == ' ') target.erase(target.begin());
        parsed = !target.empty();
    }
    if (!parsed || target.empty()) {
        PrecedentRouteResult r;
        r.target = std::string(smiles);
        r.note = "the SMILES could not be parsed";
        return r;
    }
    Searcher searcher(db, options);
    PrecedentRouteResult res = searcher.run(target, cancel);
    res.target_parsed = true;
    std::vector<std::string> notes;
    if (!rdkit_adapter_built())
        notes.push_back("RDKit is not compiled in: the SMILES is used as given and only literature "
                        "steps (exact ORD products) are searched");
    else if (options.use_templates && !res.templates_available)
        notes.push_back("no retro-template has enough ORD evidence in this database");
    if (!res.molecule_index)
        notes.push_back("this database has no molecules table, so building blocks are recognized by "
                        "size only (add it with tools/ord/add_molecule_index.py)");
    if (res.target_usage && res.target_usage->n_reactant >= options.building_block_min_uses)
        notes.push_back("the target itself is a reactant in " +
                        thousands(res.target_usage->n_reactant) +
                        " ORD reactions - it may be purchasable");
    if (res.stopped_early) notes.push_back("search stopped at its expansion or time limit");
    if (res.routes.empty()) notes.push_back("no route found within the depth limit");
    for (std::size_t i = 0; i < notes.size(); ++i) res.note += (i ? "; " : "") + notes[i];
    return res;
}

int smiles_heavy_atom_count(std::string_view s) noexcept {
    int n = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '[') {
            std::size_t j = i + 1;
            while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;  // isotope
            const bool hydrogen =
                j < s.size() && s[j] == 'H' &&
                !(j + 1 < s.size() && (s[j + 1] == 'e' || s[j + 1] == 'f' || s[j + 1] == 'g' ||
                                       s[j + 1] == 'o' || s[j + 1] == 's'));
            if (!hydrogen) ++n;
            const std::size_t close = s.find(']', i);
            if (close == std::string_view::npos) break;
            i = close;
            continue;
        }
        switch (c) {
            case 'B': case 'C': case 'N': case 'O': case 'P': case 'S': case 'F': case 'I':
            case 'b': case 'c': case 'n': case 'o': case 'p': case 's':
                ++n;
                break;
            default:
                break;  // bonds, ring digits, branches, the 'l'/'r' of Cl/Br
        }
    }
    return n;
}

std::string format_precedent_route(const PrecedentRoute& r, std::size_t rank) {
    std::ostringstream o;
    o << "Route " << rank << ": score " << fmt2(r.score) << ", " << r.steps.size() << " step"
      << (r.steps.size() == 1 ? "" : "s") << " (" << r.literature_steps << " literature, "
      << r.template_steps << " template), "
      << (r.complete ? "complete" : "incomplete") << "\n";
    for (std::size_t i = 0; i < r.steps.size(); ++i) {
        const RouteStep& st = r.steps[i];
        std::string pre;
        for (std::size_t k = 0; k < st.precursors.size(); ++k)
            pre += (k ? "." : "") + st.precursors[k];
        o << "  Step " << (i + 1) << " ("
          << (st.kind == RouteStepKind::Literature ? std::string("ORD literature")
                                                   : "template: " + st.template_name)
          << "): " << pre << ">>" << st.product << "\n";
        if (st.precedent) {
            const ReactionRecord& p = *st.precedent;
            o << "      " << p.ord_id;
            if (p.yield) o << "; yield " << fmt0(*p.yield) << " %";
            o << "; " << p.n_records << " record" << (p.n_records == 1 ? "" : "s");
            if (!p.source.empty()) o << "; " << p.source;
            if (!p.agents.empty()) o << "\n      agents: " << p.agents;
            o << "\n";
        } else {
            o << "      ORD evidence for this change: " << thousands(st.evidence.n_reactions)
              << " reactions";
            if (st.evidence.median_yield) o << ", median yield " << fmt0(*st.evidence.median_yield) << " %";
            o << " (proposed disconnection, not a literature step)\n";
        }
    }
    if (!r.starting_materials.empty()) {
        o << "  Starting materials:";
        for (std::size_t i = 0; i < r.starting_materials.size(); ++i) {
            const auto& sm = r.starting_materials[i];
            o << (i ? ";" : "") << " " << sm.smiles << " [";
            if (sm.usage.n_reactant > 0)
                o << "reactant in " << thousands(sm.usage.n_reactant) << " ORD reactions";
            else
                o << "not used as a reactant in ORD";
            if (sm.small) o << ", small molecule";
            o << "]";
        }
        o << "\n";
    }
    if (!r.unsolved.empty()) {
        o << "  Unsolved:";
        for (const auto& u : r.unsolved) o << " " << u;
        o << "\n";
    }
    return o.str();
}

std::string_view precedent_routes_provenance() noexcept {
    return "osp-precedent-routes-v1 (OSP-RXN-02): best-first retrosynthesis over ORD exact-product "
           "precedents plus 16 curated retro-templates scored by ORD change evidence; building "
           "blocks = frequent ORD reactants or small molecules";
}

}  // namespace osp
