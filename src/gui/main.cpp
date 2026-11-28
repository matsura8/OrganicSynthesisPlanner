// Organic Synthesis Planner - Qt 6 Widgets shell (first draft stub).
// SPDX-License-Identifier: Apache-2.0
//
// Configure-optional: built only when OSP_BUILD_GUI=ON and a local Qt 6 is
// found. Shows the synthetic fixture routes for the selected objective and
// the safer-reagents toggle. All values are synthetic fixtures.
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QTableWidget>
#include <QCheckBox>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QWidget>

#include "core/osp/fixtures.hpp"
#include "core/osp/ranking.hpp"

namespace {

QString money(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("<unknown>");
    return QString::number(*v.value, 'f', 2) + QStringLiteral(" USD");
}
QString energy(const osp::TriValue<double>& v) {
    if (!v.known()) return QStringLiteral("<unknown>");
    return QString::number(*v.value, 'f', 1) + QStringLiteral(" kJ/mol");
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const osp::Dataset ds = osp::make_synthetic_dataset();

    QWidget window;
    window.setWindowTitle(
        QStringLiteral("Organic Synthesis Planner - synthetic fixtures only"));

    auto* layout = new QVBoxLayout(&window);
    layout->addWidget(new QLabel(
        QStringLiteral("Dataset: %1\n%2").arg(ds.name.c_str(), ds.provenance.c_str())));

    auto* controls = new QHBoxLayout();
    auto* objective = new QComboBox();
    for (auto name : {"reagent-cost", "energy", "step-count", "safer-reagents"})
        objective->addItem(QString::fromLatin1(name));
    auto* safer = new QCheckBox(
        QStringLiteral("Prefer safer reagents (unknown hazard stays visible)"));
    controls->addWidget(new QLabel(QStringLiteral("Objective:")));
    controls->addWidget(objective);
    controls->addStretch();
    controls->addWidget(safer);
    layout->addLayout(controls);

    auto* table = new QTableWidget();
    table->setColumnCount(6);
    QStringList headers;
    headers << QStringLiteral("Rank") << QStringLiteral("Route")
            << QStringLiteral("Steps") << QStringLiteral("Reagent cost")
            << QStringLiteral("Energy") << QStringLiteral("Hazard notes");
    table->setHorizontalHeaderLabels(headers);
    layout->addWidget(table);

    auto refresh = [&] {
        osp::RankingRequest req;
        req.primary = osp::parse_objective(objective->currentText().toStdString())
                          .value_or(osp::Objective::ReagentCost);
        req.prefer_safer_reagents = safer->isChecked();
        const osp::RankingResult res = osp::rank_routes(ds, "mol-target", req);
        table->setRowCount(static_cast<int>(res.ranked.size()));
        int rank = 0;
        for (const auto& r : res.ranked) {
            QString hazard;
            if (r.facts.any_caution_hazard) hazard += QStringLiteral("caution-flagged; ");
            if (r.facts.unknown_hazard_reagents > 0)
                hazard += QStringLiteral("%1 reagent(s) hazard-unknown").arg(
                    r.facts.unknown_hazard_reagents);
            if (hazard.isEmpty()) hazard = QStringLiteral("all screened-safer");
            const int row = rank++;
            table->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
            table->setItem(row, 1, new QTableWidgetItem(
                QStringLiteral("%1 [%2]").arg(r.route_name.c_str(), r.route_id.c_str())));
            table->setItem(row, 2, new QTableWidgetItem(QString::number(r.facts.step_count)));
            table->setItem(row, 3, new QTableWidgetItem(money(r.facts.total_cost_usd)));
            table->setItem(row, 4, new QTableWidgetItem(energy(r.facts.total_energy_kj)));
            table->setItem(row, 5, new QTableWidgetItem(hazard));
        }
        if (res.ranked.empty()) {
            table->setRowCount(1);
            table->setItem(0, 1, new QTableWidgetItem(
                res.empty_reason == osp::NoRouteReason::FilteredOut
                    ? QStringLiteral("No eligible routes (safer-reagents filter)")
                    : QStringLiteral("No routes for this target")));
        }
    };
    QObject::connect(objective, &QComboBox::currentTextChanged, refresh);
    QObject::connect(safer, &QCheckBox::toggled, refresh);
    refresh();

    window.resize(900, 480);
    window.show();
    return app.exec();
}
