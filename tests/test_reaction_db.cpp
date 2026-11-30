// Organic Synthesis Planner - OSP-RXN-01 reaction database reader: schema
// checks, in-memory functional-group index search, exact product lookup,
// transformation ranking and the query parser. Uses a small fixture database
// written with the same schema as tools/ord/build_reaction_db.py.
// SPDX-License-Identifier: Apache-2.0
#include "test_framework.hpp"

#include <filesystem>
#include <string>

#include "reactions/osp/reaction_db.hpp"
#include "sqlite3.h"

using namespace osp;
namespace fs = std::filesystem;

namespace {

// bits: 0 alcohol, 1 carboxylic_acid, 2 ester, 3 amide, 4 primary_amine,
//       5 aryl_bromide, 6 biaryl, 7 boronic
std::string make_fixture(const std::string& name, bool good_schema = true) {
    const fs::path p = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove(p, ec);
    sqlite3* db = nullptr;
    sqlite3_open(p.string().c_str(), &db);
    const std::string schema = good_schema ? "osp-reaction-db-v1" : "something-else";
    const std::string sql =
        "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT);"
        "INSERT INTO meta VALUES('schema','" + schema + "'),('license','CC BY-SA 4.0'),"
        "('source','open-reaction-database/ord-data');"
        "CREATE TABLE functional_groups(bit INTEGER PRIMARY KEY, name TEXT, label TEXT, smarts TEXT);"
        "INSERT INTO functional_groups VALUES(0,'alcohol','alcohol','[CX4][OX2H]'),"
        "(1,'carboxylic_acid','carboxylic acid','[CX3](=O)[OX2H1]'),"
        "(2,'ester','ester','[#6][CX3](=O)[OX2H0][#6]'),(3,'amide','amide','[NX3][CX3](=[OX1])[#6]'),"
        "(4,'primary_amine','primary amine','[NX3;H2][CX4]'),(5,'aryl_bromide','aryl bromide','cBr'),"
        "(6,'biaryl','biaryl (aryl-aryl bond)','a-!@a'),(7,'boronic','boronic acid/ester','[BX3]([OX2])[OX2]');"
        "CREATE TABLE datasets(id INTEGER PRIMARY KEY, dataset_id TEXT, name TEXT, records INTEGER);"
        "INSERT INTO datasets VALUES(0,'ord_dataset-x','uspto-test',4);"
        "CREATE TABLE reactions(id INTEGER PRIMARY KEY, rxn_key TEXT, reactants TEXT, agents TEXT,"
        " product TEXT, products TEXT, yield REAL, temp_c REAL, type_name TEXT, dataset INTEGER,"
        " ord_id TEXT, source TEXT, n_records INTEGER, fg_r INTEGER, fg_p INTEGER, fg_gain INTEGER,"
        " fg_loss INTEGER);"
        // Fischer esterification (acid + alcohol -> ester), two variants
        "INSERT INTO reactions VALUES(1,'k1','CC(=O)O.CCO','OS(=O)(=O)O','CCOC(C)=O','',92.0,78.0,'',0,"
        "'ord-1','US1',3,3,4,4,3),"
        "(2,'k2','CCO.OC(=O)c1ccccc1','OS(=O)(=O)O','CCOC(=O)c1ccccc1','',60.0,NULL,'',0,'ord-2','US2',1,"
        "3,4,4,3),"
        // amide coupling (acid + amine -> amide), no yield
        "(3,'k3','CC(=O)O.NCc1ccccc1','','CC(=O)NCc1ccccc1','',NULL,25.0,'',0,'ord-3','US3',5,18,8,8,18),"
        // Suzuki (aryl bromide + boronic acid -> biaryl)
        "(4,'k4','Brc1ccccc1.OB(O)c1ccccc1','Pd','c1ccc(-c2ccccc2)cc1','',85.0,80.0,'Suzuki',0,'ord-4',"
        "'10.1/x',2,160,64,64,160);"
        "CREATE TABLE transformations(fg_gain INTEGER, fg_loss INTEGER, n_reactions INTEGER,"
        " n_records INTEGER, n_with_yield INTEGER, median_yield REAL, best_yield REAL, example_ids TEXT,"
        " PRIMARY KEY(fg_gain, fg_loss)) WITHOUT ROWID;"
        "INSERT INTO transformations VALUES(4,3,2,4,2,76.0,92.0,'1,2'),(8,18,1,5,0,NULL,NULL,'3'),"
        "(64,160,1,2,1,85.0,85.0,'4');"
        "CREATE INDEX idx_reactions_product ON reactions(product);";
    sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr);
    sqlite3_close(db);
    return p.string();
}

}  // namespace

TEST_CASE(reaction_db_opens_and_rejects_bad_files) {
    std::string err;
    CHECK(ReactionDb::open("/no/such/ord_reactions.sqlite", err) == nullptr);
    CHECK(err.find("not found") != std::string::npos);
    err.clear();
    CHECK(ReactionDb::open(make_fixture("osp-rxn-bad.sqlite", false), err) == nullptr);
    CHECK(err.find("unsupported reaction database schema") != std::string::npos);
    auto db = ReactionDb::open(make_fixture("osp-rxn-ok.sqlite"), err);
    CHECK(db != nullptr);
    CHECK_EQ(db->reaction_count(), 4u);
    CHECK_EQ(db->transformation_count(), 3u);
    CHECK_EQ(db->groups().size(), 8u);
    CHECK_EQ(db->meta().at("license"), std::string("CC BY-SA 4.0"));
    CHECK_EQ(*db->group_bit("ester"), 2);
    CHECK_EQ(*db->group_bit("carboxylic acid"), 1);  // label works too
    CHECK_EQ(db->describe_change(4, 3), std::string("alcohol, carboxylic acid -> ester"));
}

TEST_CASE(reaction_db_index_search_by_functional_group_change) {
    std::string err;
    auto db = ReactionDb::open(make_fixture("osp-rxn-search.sqlite"), err);
    CHECK(db != nullptr);
    ReactionQuery q;
    q.gain_all = 1u << 2;  // ester formed
    q.loss_all = 1u << 1;  // acid consumed
    auto r = db->search(q);
    CHECK_EQ(r.matched, 2u);
    CHECK_EQ(r.hits.front().id, 1);  // best yield first
    CHECK(*r.hits.front().yield == 92.0);
    CHECK_EQ(r.hits.front().dataset, std::string("uspto-test"));
    q.min_yield = 70.0;
    CHECK_EQ(db->search(q).matched, 1u);
    // Product contains an amide; unknown yields sort after known ones.
    ReactionQuery amide;
    amide.product_has = 1u << 3;
    auto a = db->search(amide);
    CHECK_EQ(a.matched, 1u);
    CHECK(!a.hits.front().yield.has_value());
    // Records sort and limits.
    ReactionQuery all;
    all.sort = ReactionQuery::Sort::Records;
    all.limit = 2;
    auto top = db->search(all);
    CHECK_EQ(top.matched, 4u);
    CHECK_EQ(top.hits.size(), 2u);
    CHECK_EQ(top.hits.front().n_records, 5);
}

TEST_CASE(reaction_db_product_lookup_and_target_ranking) {
    std::string err;
    auto db = ReactionDb::open(make_fixture("osp-rxn-target.sqlite"), err);
    CHECK(db != nullptr);
    const auto exact = db->by_product("c1ccc(-c2ccccc2)cc1");
    CHECK_EQ(exact.size(), 1u);
    CHECK_EQ(exact.front().type_name, std::string("Suzuki"));
    CHECK(db->by_product("CCCC").empty());
    // A target with an ester and an amide: both transformations apply, the
    // biaryl one does not (biaryl absent from the target).
    const auto ranked = db->transformations_forming((1u << 2) | (1u << 3), 50, 1);
    CHECK_EQ(ranked.size(), 2u);
    // The default minimum of 2 precedents drops the single amide example.
    CHECK_EQ(db->transformations_forming((1u << 2) | (1u << 3)).size(), 1u);
    // Examples: exact change only, products carrying the target groups first.
    const auto ex = db->examples_for(ranked.front(), 1u << 2);
    CHECK_EQ(ex.matched, 2u);
    CHECK_EQ(ex.hits.front().id, 1);
    const auto fallback = db->examples_for(ranked.front(), 1u << 6);  // no biaryl esters
    CHECK_EQ(fallback.matched, 2u);
    CHECK(ranked.front().fg_gain == 4u);  // more reactions and a yield -> higher score
    for (const auto& t : ranked) CHECK((t.fg_gain & 64u) == 0);
    const auto ids = db->get_many({4, 99, 1});
    CHECK_EQ(ids.size(), 2u);
    CHECK_EQ(ids[0].id, 4);
}

TEST_CASE(reaction_query_parser) {
    std::string err;
    auto db = ReactionDb::open(make_fixture("osp-rxn-parse.sqlite"), err);
    CHECK(db != nullptr);
    auto q = parse_reaction_query(*db, "+ester, -carboxylic_acid product:ester yield>=50 limit=5", err);
    CHECK(q.has_value());
    CHECK(q->gain_all == 4u);
    CHECK(q->loss_all == 2u);
    CHECK(q->product_has == 4u);
    CHECK(*q->min_yield == 50.0);
    CHECK_EQ(q->limit, 5u);
    CHECK(!parse_reaction_query(*db, "+nonsense", err).has_value());
    CHECK(err.find("unknown functional group") != std::string::npos);
    CHECK(!parse_reaction_query(*db, "ester", err).has_value());
    CHECK(find_reaction_db({"/nope/a.sqlite"}).empty() ||
          std::getenv("OSP_REACTION_DB") != nullptr);
}
