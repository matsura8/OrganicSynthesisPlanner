// Organic Synthesis Planner - searchable ORD reaction database (OSP-RXN-01).
// SPDX-License-Identifier: Apache-2.0
#include "reactions/osp/reaction_db.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <sstream>

#include "core/rdkit_adapter.hpp"
#include "sqlite3.h"

namespace osp {

namespace {

class Stmt {
  public:
    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &st_, nullptr) != SQLITE_OK) st_ = nullptr;
    }
    ~Stmt() { sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    explicit operator bool() const { return st_ != nullptr; }
    sqlite3_stmt* get() const { return st_; }
    bool step() { return st_ && sqlite3_step(st_) == SQLITE_ROW; }
    std::string text(int col) const {
        const unsigned char* t = sqlite3_column_text(st_, col);
        return t ? reinterpret_cast<const char*>(t) : std::string();
    }
    std::optional<double> real(int col) const {
        if (sqlite3_column_type(st_, col) == SQLITE_NULL) return std::nullopt;
        return sqlite3_column_double(st_, col);
    }
    std::int64_t i64(int col) const { return sqlite3_column_int64(st_, col); }

  private:
    sqlite3_stmt* st_{nullptr};
};

std::uint64_t as_mask(std::int64_t v) { return static_cast<std::uint64_t>(v); }

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

constexpr const char* kRecordColumns =
    "id, reactants, agents, product, type_name, ord_id, source, dataset, yield, temp_c, "
    "n_records, fg_r, fg_p, fg_gain, fg_loss";

ReactionRecord read_record(const Stmt& s, const std::map<int, std::string>& datasets) {
    ReactionRecord r;
    r.id = s.i64(0);
    r.reactants = s.text(1);
    r.agents = s.text(2);
    r.product = s.text(3);
    r.type_name = s.text(4);
    r.ord_id = s.text(5);
    r.source = s.text(6);
    const auto it = datasets.find(static_cast<int>(s.i64(7)));
    if (it != datasets.end()) r.dataset = it->second;
    r.yield = s.real(8);
    r.temp_c = s.real(9);
    r.n_records = static_cast<int>(s.i64(10));
    r.fg_r = as_mask(s.i64(11));
    r.fg_p = as_mask(s.i64(12));
    r.fg_gain = as_mask(s.i64(13));
    r.fg_loss = as_mask(s.i64(14));
    return r;
}

}  // namespace

std::unique_ptr<ReactionDb> ReactionDb::open(const std::string& path, std::string& error) {
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_ptr<ReactionDb> db(new ReactionDb());
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        error = "reaction database not found: " + path;
        return nullptr;
    }
    if (sqlite3_open_v2(path.c_str(), &db->db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX,
                        nullptr) != SQLITE_OK) {
        error = "cannot open reaction database: " +
                std::string(db->db_ ? sqlite3_errmsg(db->db_) : "out of memory");
        return nullptr;
    }
    sqlite3_exec(db->db_, "PRAGMA query_only=1; PRAGMA mmap_size=268435456; PRAGMA cache_size=-65536;",
                 nullptr, nullptr, nullptr);
    {
        Stmt s(db->db_, "SELECT key, value FROM meta");
        if (!s) {
            error = "not an OSP reaction database (no meta table)";
            return nullptr;
        }
        while (s.step()) db->meta_[s.text(0)] = s.text(1);
    }
    if (db->meta_["schema"] != "osp-reaction-db-v1") {
        error = "unsupported reaction database schema '" + db->meta_["schema"] + "'";
        return nullptr;
    }
    {
        Stmt s(db->db_, "SELECT bit, name, label, smarts FROM functional_groups ORDER BY bit");
        while (s.step())
            db->groups_.push_back({static_cast<int>(s.i64(0)), s.text(1), s.text(2), s.text(3)});
    }
    {
        Stmt s(db->db_, "SELECT id, name FROM datasets");
        while (s.step()) db->dataset_names_[static_cast<int>(s.i64(0))] = s.text(1);
    }
    {
        Stmt c(db->db_, "SELECT COUNT(*) FROM reactions");
        if (c.step()) db->index_.reserve(static_cast<std::size_t>(c.i64(0)));
        Stmt s(db->db_,
               "SELECT id, fg_r, fg_p, fg_gain, fg_loss, yield, n_records FROM reactions ORDER BY id");
        if (!s) {
            error = "reaction table missing";
            return nullptr;
        }
        while (s.step()) {
            const auto y = s.real(5);
            db->index_.push_back({as_mask(s.i64(1)), as_mask(s.i64(2)), as_mask(s.i64(3)),
                                  as_mask(s.i64(4)), s.i64(0),
                                  y ? static_cast<float>(*y)
                                    : std::numeric_limits<float>::quiet_NaN(),
                                  static_cast<std::int32_t>(s.i64(6))});
        }
    }
    {
        Stmt s(db->db_,
               "SELECT fg_gain, fg_loss, n_reactions, n_records, n_with_yield, median_yield, "
               "best_yield FROM transformations");
        while (s.step()) {
            TransformationSummary t;
            t.fg_gain = as_mask(s.i64(0));
            t.fg_loss = as_mask(s.i64(1));
            t.n_reactions = s.i64(2);
            t.n_records = s.i64(3);
            t.n_with_yield = s.i64(4);
            t.median_yield = s.real(5);
            t.best_yield = s.real(6);
            db->trans_.push_back(t);
        }
    }
    {
        Stmt s(db->db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='molecules'");
        db->has_molecules_ = s.step();
    }
    db->load_ms_ = ms_since(t0);
    return db;
}

ReactionDb::~ReactionDb() {
    if (db_) sqlite3_close(db_);
}

std::optional<int> ReactionDb::group_bit(std::string_view name) const {
    for (const auto& g : groups_)
        if (g.name == name || g.label == name) return g.bit;
    return std::nullopt;
}

std::string ReactionDb::describe_mask(std::uint64_t mask) const {
    std::string out;
    for (const auto& g : groups_)
        if (mask >> g.bit & 1u) {
            if (!out.empty()) out += ", ";
            out += g.label;
        }
    return out;
}

std::string ReactionDb::describe_change(std::uint64_t gain, std::uint64_t loss) const {
    const std::string from = describe_mask(loss), to = describe_mask(gain);
    if (from.empty() && to.empty()) return "no functional-group change";
    if (from.empty()) return "forms " + to;
    if (to.empty()) return "consumes " + from;
    return from + " -> " + to;
}

std::vector<ReactionRecord> ReactionDb::get_many(const std::vector<std::int64_t>& ids) const {
    std::vector<ReactionRecord> out;
    if (ids.empty()) return out;
    std::map<std::int64_t, ReactionRecord> found;
    for (std::size_t start = 0; start < ids.size(); start += 500) {
        std::string sql = std::string("SELECT ") + kRecordColumns + " FROM reactions WHERE id IN (";
        const std::size_t end = std::min(ids.size(), start + 500);
        for (std::size_t i = start; i < end; ++i) {
            if (i > start) sql += ",";
            sql += std::to_string(ids[i]);
        }
        sql += ")";
        Stmt s(db_, sql.c_str());
        while (s.step()) {
            ReactionRecord r = read_record(s, dataset_names_);
            found.emplace(r.id, std::move(r));
        }
    }
    for (auto id : ids) {
        auto it = found.find(id);
        if (it != found.end()) out.push_back(it->second);
    }
    return out;
}

ReactionSearchResult ReactionDb::search(const ReactionQuery& q) const {
    const auto t0 = std::chrono::steady_clock::now();
    ReactionSearchResult res;
    std::vector<const IndexRow*> hits;
    const float floor = q.min_yield ? static_cast<float>(*q.min_yield) : 0.0f;
    for (const IndexRow& r : index_) {
        if ((r.fg_gain & q.gain_all) != q.gain_all) continue;
        if ((r.fg_loss & q.loss_all) != q.loss_all) continue;
        if ((r.fg_p & q.product_has) != q.product_has) continue;
        if ((r.fg_r & q.reactant_has) != q.reactant_has) continue;
        if (q.min_yield && !(r.yield >= floor)) continue;  // NaN fails
        hits.push_back(&r);
    }
    res.matched = hits.size();
    const std::size_t keep = std::min(q.limit, hits.size());
    auto better = [&](const IndexRow* a, const IndexRow* b) {
        if (q.sort == ReactionQuery::Sort::Records && a->n_records != b->n_records)
            return a->n_records > b->n_records;
        const bool ya = !std::isnan(a->yield), yb = !std::isnan(b->yield);
        if (ya != yb) return ya;
        if (ya && a->yield != b->yield) return a->yield > b->yield;
        if (a->n_records != b->n_records) return a->n_records > b->n_records;
        return a->id < b->id;
    };
    std::partial_sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(keep), hits.end(),
                      better);
    std::vector<std::int64_t> ids;
    for (std::size_t i = 0; i < keep; ++i) ids.push_back(hits[i]->id);
    res.hits = get_many(ids);
    res.milliseconds = ms_since(t0);
    return res;
}

std::vector<ReactionRecord> ReactionDb::by_product(const std::string& canonical_smiles,
                                                   std::size_t limit) const {
    std::vector<ReactionRecord> out;
    const std::string sql = std::string("SELECT ") + kRecordColumns +
                            " FROM reactions WHERE product = ?1 ORDER BY yield IS NULL, yield DESC, "
                            "n_records DESC LIMIT ?2";
    Stmt s(db_, sql.c_str());
    if (!s) return out;
    sqlite3_bind_text(s.get(), 1, canonical_smiles.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s.get(), 2, static_cast<sqlite3_int64>(limit));
    while (s.step()) out.push_back(read_record(s, dataset_names_));
    return out;
}

std::vector<TransformationSummary> ReactionDb::transformations_forming(
    std::uint64_t target_groups, std::size_t limit, std::int64_t min_reactions) const {
    std::vector<TransformationSummary> out;
    for (const auto& t : trans_) {
        if (t.fg_gain == 0 || (t.fg_gain & ~target_groups) != 0) continue;
        if (t.n_reactions < min_reactions) continue;
        TransformationSummary s = t;
        const double support = std::log10(1.0 + static_cast<double>(t.n_reactions));
        const double yield = t.median_yield ? *t.median_yield / 100.0 : 0.5;
        const int coverage = std::popcount(t.fg_gain);
        const int complexity = coverage + std::popcount(t.fg_loss);
        s.score = support * (0.6 + 0.4 * yield) + 0.5 * std::min(coverage, 3) -
                  0.15 * std::max(0, complexity - 4);
        out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.n_reactions > b.n_reactions;
    });
    if (out.size() > limit) out.resize(limit);
    return out;
}

ReactionSearchResult ReactionDb::examples_for(const TransformationSummary& t,
                                              std::uint64_t target_groups, std::size_t limit) const {
    const auto t0 = std::chrono::steady_clock::now();
    auto pick = [&](std::uint64_t product_has) {
        std::vector<const IndexRow*> hits;
        for (const IndexRow& r : index_)
            if (r.fg_gain == t.fg_gain && r.fg_loss == t.fg_loss &&
                (r.fg_p & product_has) == product_has)
                hits.push_back(&r);
        return hits;
    };
    std::vector<const IndexRow*> hits = pick(target_groups);
    if (hits.empty()) hits = pick(0);
    ReactionSearchResult res;
    res.matched = hits.size();
    const std::size_t keep = std::min(limit, hits.size());
    std::partial_sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(keep), hits.end(),
                      [](const IndexRow* a, const IndexRow* b) {
                          const bool ya = !std::isnan(a->yield), yb = !std::isnan(b->yield);
                          if (ya != yb) return ya;
                          if (ya && a->yield != b->yield) return a->yield > b->yield;
                          if (a->n_records != b->n_records) return a->n_records > b->n_records;
                          return a->id < b->id;
                      });
    std::vector<std::int64_t> ids;
    for (std::size_t i = 0; i < keep; ++i) ids.push_back(hits[i]->id);
    res.hits = get_many(ids);
    res.milliseconds = ms_since(t0);
    return res;
}

std::optional<MoleculeUsage> ReactionDb::molecule_usage(const std::string& canonical_smiles) const {
    if (!has_molecules_) return std::nullopt;
    Stmt s(db_, "SELECT n_reactant, n_product FROM molecules WHERE smiles = ?1");
    if (!s) return std::nullopt;
    sqlite3_bind_text(s.get(), 1, canonical_smiles.c_str(), -1, SQLITE_TRANSIENT);
    MoleculeUsage u;
    if (s.step()) {
        u.n_reactant = s.i64(0);
        u.n_product = s.i64(1);
    }
    return u;
}

ChangeEvidence ReactionDb::change_evidence(
    const std::vector<std::pair<std::uint64_t, std::uint64_t>>& any_of) const {
    ChangeEvidence ev;
    if (any_of.empty()) return ev;
    std::vector<float> yields;
    for (const IndexRow& r : index_) {
        bool hit = false;
        for (const auto& [g, l] : any_of)
            if ((g | l) != 0 && (r.fg_gain & g) == g && (r.fg_loss & l) == l) {
                hit = true;
                break;
            }
        if (!hit) continue;
        ++ev.n_reactions;
        if (!std::isnan(r.yield)) yields.push_back(r.yield);
    }
    ev.n_with_yield = static_cast<std::int64_t>(yields.size());
    if (!yields.empty()) {
        const auto mid = yields.begin() + static_cast<std::ptrdiff_t>(yields.size() / 2);
        std::nth_element(yields.begin(), mid, yields.end());
        ev.median_yield = *mid;
    }
    return ev;
}

std::optional<TargetGroups> perceive_target(const ReactionDb& db, std::string_view smiles) {
    const auto canon = rdkit_canonical_smiles(smiles);
    if (!canon) return std::nullopt;
    std::vector<std::string> smarts;
    for (const auto& g : db.groups()) smarts.push_back(g.smarts);
    const auto counts = rdkit_substructure_counts(*canon, smarts);
    if (!counts) return std::nullopt;
    TargetGroups t;
    t.canonical_smiles = *canon;
    for (std::size_t i = 0; i < counts->size(); ++i)
        if ((*counts)[i] > 0) t.mask |= std::uint64_t{1} << db.groups()[i].bit;
    return t;
}

std::optional<ReactionQuery> parse_reaction_query(const ReactionDb& db, std::string_view spec,
                                                  std::string& error) {
    ReactionQuery q;
    std::string s(spec);
    for (char& c : s)
        if (c == ',' || c == ';') c = ' ';
    std::istringstream in(s);
    std::string tok;
    while (in >> tok) {
        auto bit_of = [&](const std::string& name) -> std::optional<int> {
            std::string n = name;
            for (char& c : n)
                if (c == ' ') c = '_';
            auto b = db.group_bit(n);
            if (!b) b = db.group_bit(name);
            if (!b) error = "unknown functional group '" + name + "'";
            return b;
        };
        if (tok.rfind("yield>=", 0) == 0) {
            q.min_yield = std::atof(tok.c_str() + 7);
        } else if (tok.rfind("limit=", 0) == 0) {
            q.limit = static_cast<std::size_t>(std::max(1, std::atoi(tok.c_str() + 6)));
        } else if (tok == "sort=records") {
            q.sort = ReactionQuery::Sort::Records;
        } else if (tok.size() > 1 && (tok[0] == '+' || tok[0] == '-')) {
            const auto b = bit_of(tok.substr(1));
            if (!b) return std::nullopt;
            (tok[0] == '+' ? q.gain_all : q.loss_all) |= std::uint64_t{1} << *b;
        } else if (tok.rfind("product:", 0) == 0 || tok.rfind("reactant:", 0) == 0) {
            const bool product = tok[0] == 'p';
            const auto b = bit_of(tok.substr(product ? 8 : 9));
            if (!b) return std::nullopt;
            (product ? q.product_has : q.reactant_has) |= std::uint64_t{1} << *b;
        } else {
            error = "cannot read '" + tok + "' (use +group, -group, product:group, "
                    "reactant:group, yield>=N, limit=N)";
            return std::nullopt;
        }
    }
    return q;
}

std::string find_reaction_db(const std::vector<std::string>& candidates) {
#ifdef _MSC_VER
#pragma warning(suppress : 4996)  // read-only lookup
#endif
    if (const char* env = std::getenv("OSP_REACTION_DB"); env && *env) return env;
    std::error_code ec;
    for (const auto& c : candidates)
        if (std::filesystem::is_regular_file(c, ec)) return c;
    return {};
}

std::string_view reaction_db_provenance() noexcept {
    return "osp-reaction-db-v1 (OSP-RXN-01): distinct reactions from the Open Reaction Database "
           "snapshot (CC BY-SA 4.0) with functional-group masks; in-memory mask index + SQLite "
           "row store";
}

}  // namespace osp
