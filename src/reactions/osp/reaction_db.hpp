// Organic Synthesis Planner - searchable ORD reaction database (OSP-RXN-01).
// SPDX-License-Identifier: Apache-2.0
//
// Read-only access to the SQLite file written by tools/ord/build_reaction_db.py
// from the pinned Open Reaction Database snapshot (CC BY-SA 4.0): about 2.4
// million ORD records reduced to distinct reactions (reactants >> main
// product), each with four 64-bit functional-group masks - groups present in
// the contributing reactants, present in the product, formed, consumed.
//
// Search strategy (fast on a desktop):
//  * On open, the masks, best yield and record count of every reaction are
//    loaded into a compact in-memory index (~40 bytes per reaction). Any
//    combination of "groups formed / consumed / present in product / present
//    in reactants" plus a yield floor is a single linear scan with bit
//    operations - tens of milliseconds for millions of reactions.
//  * Only the rows to show are then fetched from SQLite by primary key.
//  * Exact product lookup uses the indexed canonical SMILES column.
//  * Transformation statistics (every formed/consumed pair with counts and
//    yields) are precomputed in the file and loaded into memory; "what
//    reactions form the groups this target has" ranks those.
//
// Functional-group definitions (bit, name, label, SMARTS) are read from the
// file itself, so the app always uses the builder's definitions.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct sqlite3;

namespace osp {

struct ReactionFunctionalGroup {
    int bit{0};
    std::string name;    // e.g. "carboxylic_acid"
    std::string label;   // e.g. "carboxylic acid"
    std::string smarts;
};

struct ReactionRecord {
    std::int64_t id{0};
    std::string reactants;   // canonical SMILES, '.'-joined
    std::string agents;      // reagents/solvents/catalysts (SMILES or names)
    std::string product;     // main product, canonical SMILES
    std::string type_name;   // reaction class when the dataset names one
    std::string ord_id;      // ORD reaction id of the representative record
    std::string source;      // patent number, DOI or URL
    std::string dataset;     // dataset name
    std::optional<double> yield;   // best reported yield (%)
    std::optional<double> temp_c;
    int n_records{1};        // ORD records describing this reaction
    std::uint64_t fg_r{0}, fg_p{0}, fg_gain{0}, fg_loss{0};
};

struct TransformationSummary {
    std::uint64_t fg_gain{0};
    std::uint64_t fg_loss{0};
    std::int64_t n_reactions{0};
    std::int64_t n_records{0};
    std::int64_t n_with_yield{0};
    std::optional<double> median_yield;
    std::optional<double> best_yield;
    double score{0.0};       // ranking score (transformations_forming)
};

struct ReactionQuery {
    std::uint64_t gain_all{0};      // every one of these groups is formed
    std::uint64_t loss_all{0};      // every one of these groups is consumed
    std::uint64_t product_has{0};   // the product contains all of these
    std::uint64_t reactant_has{0};  // the reactants contain all of these
    std::optional<double> min_yield;  // implies a reported yield
    std::size_t limit{50};
    enum class Sort { Yield, Records } sort{Sort::Yield};
};

// OSP-RXN-02: how often a molecule appears in ORD (molecules table).
struct MoleculeUsage {
    std::int64_t n_reactant{0};  // distinct reactions using it as a reactant
    std::int64_t n_product{0};   // distinct reactions making it
};

// Evidence for a kind of functional-group change: every reaction whose
// formed/consumed groups include at least one of the (gain, loss) pairs.
struct ChangeEvidence {
    std::int64_t n_reactions{0};
    std::int64_t n_with_yield{0};
    std::optional<double> median_yield;
};

struct ReactionSearchResult {
    std::size_t matched{0};        // all matches (before the limit)
    std::vector<ReactionRecord> hits;
    double milliseconds{0.0};
};

class ReactionDb {
  public:
    // Opens read-only and builds the in-memory index. nullptr + error on
    // failure (missing file, wrong schema, ...).
    static std::unique_ptr<ReactionDb> open(const std::string& path, std::string& error);
    ~ReactionDb();
    ReactionDb(const ReactionDb&) = delete;
    ReactionDb& operator=(const ReactionDb&) = delete;

    [[nodiscard]] const std::map<std::string, std::string>& meta() const noexcept { return meta_; }
    [[nodiscard]] std::size_t reaction_count() const noexcept { return index_.size(); }
    [[nodiscard]] std::size_t transformation_count() const noexcept { return trans_.size(); }
    [[nodiscard]] double load_milliseconds() const noexcept { return load_ms_; }
    [[nodiscard]] const std::vector<ReactionFunctionalGroup>& groups() const noexcept { return groups_; }
    [[nodiscard]] std::optional<int> group_bit(std::string_view name) const;
    // "ester, amide" (labels) / "carboxylic acid -> ester" style text.
    [[nodiscard]] std::string describe_mask(std::uint64_t mask) const;
    [[nodiscard]] std::string describe_change(std::uint64_t gain, std::uint64_t loss) const;

    // In-memory index scan, then fetch of the top `limit` rows.
    [[nodiscard]] ReactionSearchResult search(const ReactionQuery& q) const;
    // Exact main-product match on canonical SMILES.
    [[nodiscard]] std::vector<ReactionRecord> by_product(const std::string& canonical_smiles,
                                                         std::size_t limit = 50) const;
    // Transformations whose formed groups are all present in the target
    // (and form at least one) with at least `min_reactions` precedents,
    // ranked mainly by evidence (how often they are reported, median yield),
    // then by how many of the target's groups they form; rearrangements that
    // touch many groups at once are ranked down.
    [[nodiscard]] std::vector<TransformationSummary> transformations_forming(
        std::uint64_t target_groups, std::size_t limit = 50, std::int64_t min_reactions = 2) const;
    // Example reactions for one transformation: exactly that change, best
    // yields first, preferring products that also carry all `target_groups`
    // (the closest precedents for that target); falls back to any product.
    [[nodiscard]] ReactionSearchResult examples_for(const TransformationSummary& t,
                                                    std::uint64_t target_groups,
                                                    std::size_t limit = 50) const;
    // OSP-RXN-02. Usage counts for a canonical SMILES; nullopt when the file
    // has no molecules table (add it with tools/ord/add_molecule_index.py) -
    // a known file without the molecule gives {0, 0}.
    [[nodiscard]] bool has_molecule_index() const noexcept { return has_molecules_; }
    [[nodiscard]] std::optional<MoleculeUsage> molecule_usage(const std::string& canonical_smiles) const;
    // Reactions whose change contains (gain ⊇ g and loss ⊇ l) for any listed
    // pair; one scan of the in-memory index.
    [[nodiscard]] ChangeEvidence change_evidence(
        const std::vector<std::pair<std::uint64_t, std::uint64_t>>& any_of) const;
    // Rows by id (in the given order; unknown ids are skipped).
    [[nodiscard]] std::vector<ReactionRecord> get_many(const std::vector<std::int64_t>& ids) const;

  private:
    ReactionDb() = default;
    struct IndexRow {
        std::uint64_t fg_r, fg_p, fg_gain, fg_loss;
        std::int64_t id;
        float yield;      // NaN when unknown
        std::int32_t n_records;
    };
    sqlite3* db_{nullptr};
    std::map<std::string, std::string> meta_;
    std::vector<ReactionFunctionalGroup> groups_;
    std::vector<IndexRow> index_;
    std::vector<TransformationSummary> trans_;
    std::map<int, std::string> dataset_names_;
    double load_ms_{0.0};
    bool has_molecules_{false};
};

// Functional groups of a molecule (SMILES) using the database's SMARTS, via
// RDKit. nullopt when RDKit is not compiled in or the SMILES does not parse.
struct TargetGroups {
    std::string canonical_smiles;
    std::uint64_t mask{0};
};
[[nodiscard]] std::optional<TargetGroups> perceive_target(const ReactionDb& db,
                                                          std::string_view smiles);

// Parse a query such as "+ester -carboxylic_acid product:amide yield>=70"
// (comma or space separated; names or labels). Unknown names -> nullopt.
[[nodiscard]] std::optional<ReactionQuery> parse_reaction_query(const ReactionDb& db,
                                                                std::string_view spec,
                                                                std::string& error);

// Database path from OSP_REACTION_DB, else the first existing candidate.
[[nodiscard]] std::string find_reaction_db(const std::vector<std::string>& candidates);

[[nodiscard]] std::string_view reaction_db_provenance() noexcept;

}  // namespace osp
