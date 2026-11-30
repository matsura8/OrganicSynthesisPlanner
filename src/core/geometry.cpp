// Organic Synthesis Planner - automatic geometry optimisation (OSP-UI-02).
// SPDX-License-Identifier: Apache-2.0
//
// See geometry.hpp for the model. Data sources:
//  * Typical bond lengths: averages of experimental gas-phase and crystal
//    structure values as tabulated in standard references (CRC Handbook of
//    Chemistry and Physics, "Bond lengths in organic compounds"; Allen et
//    al., J. Chem. Soc. Perkin Trans. 2, 1987, S1-S19).
//  * Covalent radii: Cordero et al., Dalton Trans. 2008, 2832-2838.
//  * Bond-order correction: Pauling, d(n) = d(1) - 0.60 log10(n).
#include "core/osp/geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace osp {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadToDeg = 180.0 / kPi;

struct V3 {
    double x{0.0}, y{0.0}, z{0.0};
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double norm(V3 a) { return std::sqrt(dot(a, a)); }

// Covalent single-bond radii (Angstrom), Cordero et al. 2008 (C: sp3).
double covalent_radius(std::string_view e, bool* known) {
    static const std::map<std::string, double, std::less<>> kR = {
        {"H", 0.31}, {"C", 0.76}, {"N", 0.71}, {"O", 0.66}, {"F", 0.57},
        {"P", 1.07}, {"S", 1.05}, {"Cl", 1.02}, {"Br", 1.20}, {"I", 1.39},
        {"Na", 1.66}, {"B", 0.84}, {"Si", 1.11}, {"Se", 1.20}, {"K", 2.03},
        {"Li", 1.28}, {"Mg", 1.41},
    };
    const auto it = kR.find(e);
    if (known) *known = it != kR.end();
    return it != kR.end() ? it->second : 0.76;
}

char order_symbol(BondOrder o) {
    switch (o) {
        case BondOrder::Double: return '=';
        case BondOrder::Triple: return '#';
        case BondOrder::Aromatic: return ':';
        default: return '-';
    }
}

double order_value(BondOrder o) {
    switch (o) {
        case BondOrder::Double: return 2.0;
        case BondOrder::Triple: return 3.0;
        case BondOrder::Aromatic: return 1.5;
        default: return 1.0;
    }
}

// Typical bond lengths (Angstrom) keyed "A?B" with A <= B alphabetically.
const std::map<std::string, double, std::less<>>& bond_table() {
    static const std::map<std::string, double, std::less<>> kT = {
        {"C-C", 1.54}, {"C=C", 1.34}, {"C#C", 1.20}, {"C:C", 1.40},
        {"C-N", 1.47}, {"C=N", 1.28}, {"C#N", 1.16}, {"C:N", 1.34},
        {"C-O", 1.43}, {"C=O", 1.21}, {"C:O", 1.36}, {"C#O", 1.13},
        {"C-H", 1.09}, {"H-N", 1.01}, {"H-O", 0.96}, {"H-S", 1.34},
        {"C-F", 1.35}, {"C-Cl", 1.77}, {"Br-C", 1.94}, {"C-I", 2.14},
        {"C-S", 1.82}, {"C=S", 1.61}, {"C:S", 1.71}, {"C-P", 1.84},
        {"N-N", 1.45}, {"N=N", 1.25}, {"N#N", 1.10}, {"N:N", 1.35},
        {"N-O", 1.40}, {"N=O", 1.21}, {"O-O", 1.48}, {"S-S", 2.05},
        {"O-P", 1.60}, {"O=P", 1.48}, {"O-S", 1.58}, {"O=S", 1.43},
        {"H-H", 0.74}, {"Cl-Cl", 1.99}, {"F-F", 1.42},
    };
    return kT;
}

std::string canonical_element(std::string_view e) {
    if (e == "*" || e.empty()) return "C";
    std::string s(e);
    // Aromatic lowercase SMILES symbols (c, n, o, s) map to the element.
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 32);
    return s;
}

// Deterministic small offset so sp3 centres can leave the drawing plane.
double seed_z(std::size_t i) {
    return 0.35 * std::sin(1.7 * static_cast<double>(i) + 0.4);
}

struct AngleTerm {
    std::size_t a, b, c;  // b is the centre
    double cos0;
    double ideal_deg;
};

struct PlaneTerm {
    std::size_t centre, n1, n2, n3;
};

struct PairTerm {
    std::size_t i, j;
    double d_min;
};

struct Model {
    std::vector<std::pair<std::size_t, std::size_t>> bonds;  // atom slots
    std::vector<double> r0;
    std::vector<AngleTerm> angles;
    std::vector<PlaneTerm> planes;
    std::vector<PairTerm> pairs;
};

constexpr double kBond = 300.0;
constexpr double kAngle = 120.0;
constexpr double kPlane = 60.0;
constexpr double kRepel = 15.0;

double plane_height(const std::vector<V3>& p, const PlaneTerm& t) {
    const V3 n = cross(p[t.n2] - p[t.n1], p[t.n3] - p[t.n1]);
    const double len = norm(n);
    if (len < 1e-9) return 0.0;
    return dot(p[t.centre] - p[t.n1], n) / len;
}

double energy_and_gradient(const Model& m, const std::vector<V3>& p,
                           std::vector<V3>* grad) {
    double e = 0.0;
    if (grad) std::fill(grad->begin(), grad->end(), V3{});
    for (std::size_t k = 0; k < m.bonds.size(); ++k) {
        const auto [i, j] = m.bonds[k];
        const V3 d = p[i] - p[j];
        const double r = std::max(norm(d), 1e-9);
        const double dr = r - m.r0[k];
        e += kBond * dr * dr;
        if (grad) {
            const V3 g = d * (2.0 * kBond * dr / r);
            (*grad)[i] = (*grad)[i] + g;
            (*grad)[j] = (*grad)[j] - g;
        }
    }
    for (const auto& t : m.angles) {
        const V3 u = p[t.a] - p[t.b];
        const V3 v = p[t.c] - p[t.b];
        const double lu = std::max(norm(u), 1e-9);
        const double lv = std::max(norm(v), 1e-9);
        const double cs = dot(u, v) / (lu * lv);
        // Linear centres use E = 2k(1 + cos), which stays harmonic in the
        // angle near 180 deg (the squared-cosine form is quartic there and
        // converges very slowly).
        const bool linear = t.cos0 < -0.9999;
        const double dc = cs - t.cos0;
        e += linear ? 2.0 * kAngle * (1.0 + cs) : kAngle * dc * dc;
        if (grad) {
            const double f = linear ? 2.0 * kAngle : 2.0 * kAngle * dc;
            const V3 ga = (v * (1.0 / (lu * lv)) - u * (cs / (lu * lu))) * f;
            const V3 gc = (u * (1.0 / (lu * lv)) - v * (cs / (lv * lv))) * f;
            (*grad)[t.a] = (*grad)[t.a] + ga;
            (*grad)[t.c] = (*grad)[t.c] + gc;
            (*grad)[t.b] = (*grad)[t.b] - ga - gc;
        }
    }
    for (const auto& t : m.planes) {
        const double h = plane_height(p, t);
        e += kPlane * h * h;
        if (grad) {
            // Small term over four atoms: central differences are cheap
            // and avoid a long analytic derivative.
            const std::array<std::size_t, 4> ids = {t.centre, t.n1, t.n2, t.n3};
            std::vector<V3> q = p;
            for (std::size_t id : ids) {
                for (int axis = 0; axis < 3; ++axis) {
                    double* c = axis == 0 ? &q[id].x : axis == 1 ? &q[id].y : &q[id].z;
                    const double keep = *c;
                    constexpr double kH = 1e-5;
                    *c = keep + kH;
                    const double hp = plane_height(q, t);
                    *c = keep - kH;
                    const double hm = plane_height(q, t);
                    *c = keep;
                    const double g = kPlane * (hp * hp - hm * hm) / (2.0 * kH);
                    if (axis == 0) (*grad)[id].x += g;
                    else if (axis == 1) (*grad)[id].y += g;
                    else (*grad)[id].z += g;
                }
            }
        }
    }
    for (const auto& t : m.pairs) {
        const V3 d = p[t.i] - p[t.j];
        const double r = std::max(norm(d), 1e-9);
        if (r >= t.d_min) continue;
        const double dr = t.d_min - r;
        e += kRepel * dr * dr;
        if (grad) {
            const V3 g = d * (-2.0 * kRepel * dr / r);
            (*grad)[t.i] = (*grad)[t.i] + g;
            (*grad)[t.j] = (*grad)[t.j] - g;
        }
    }
    return e;
}

// Top-two principal axes of a point set (power iteration with deflation).
std::pair<V3, V3> principal_axes(const std::vector<V3>& p, V3 centre) {
    double c[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    for (const V3& q : p) {
        const double d[3] = {q.x - centre.x, q.y - centre.y, q.z - centre.z};
        for (int r = 0; r < 3; ++r)
            for (int s = 0; s < 3; ++s) c[r][s] += d[r] * d[s];
    }
    auto power = [&](V3 start) {
        V3 v = start;
        for (int it = 0; it < 100; ++it) {
            V3 w{c[0][0] * v.x + c[0][1] * v.y + c[0][2] * v.z,
                 c[1][0] * v.x + c[1][1] * v.y + c[1][2] * v.z,
                 c[2][0] * v.x + c[2][1] * v.y + c[2][2] * v.z};
            const double n = norm(w);
            if (n < 1e-12) return start;
            v = w * (1.0 / n);
        }
        return v;
    };
    V3 e1 = power({1.0, 0.3, 0.1});
    // Deflate: remove the first axis' contribution.
    double lambda = 0.0;
    {
        const V3 w{c[0][0] * e1.x + c[0][1] * e1.y + c[0][2] * e1.z,
                   c[1][0] * e1.x + c[1][1] * e1.y + c[1][2] * e1.z,
                   c[2][0] * e1.x + c[2][1] * e1.y + c[2][2] * e1.z};
        lambda = dot(w, e1);
    }
    const double ev[3] = {e1.x, e1.y, e1.z};
    for (int r = 0; r < 3; ++r)
        for (int s = 0; s < 3; ++s) c[r][s] -= lambda * ev[r] * ev[s];
    V3 e2 = power({0.2, 1.0, 0.3});
    // Re-orthogonalise and fall back when the set is (nearly) linear.
    e2 = e2 - e1 * dot(e2, e1);
    if (norm(e2) < 1e-6) {
        e2 = std::fabs(e1.x) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
        e2 = e2 - e1 * dot(e2, e1);
    }
    e2 = e2 * (1.0 / norm(e2));
    return {e1, e2};
}

}  // namespace

double reference_bond_length(std::string_view a, std::string_view b, BondOrder order,
                             std::string* source) {
    std::string ea = canonical_element(a), eb = canonical_element(b);
    if (eb < ea) std::swap(ea, eb);
    const std::string key = ea + order_symbol(order) + eb;
    const auto& table = bond_table();
    const auto it = table.find(key);
    if (it != table.end()) {
        if (source) *source = "table " + key;
        return it->second;
    }
    bool ka = true, kb = true;
    const double d1 = covalent_radius(ea, &ka) + covalent_radius(eb, &kb);
    if (source)
        *source = (ka && kb) ? "covalent radii"
                             : "covalent radii (unknown element, carbon radius used)";
    return d1 - 0.60 * std::log10(order_value(order));
}

double ideal_angle_degrees(std::string_view h) noexcept {
    if (h == "sp") return 180.0;
    if (h == "sp2") return 120.0;
    return 109.4712206;  // tetrahedral, acos(-1/3)
}

std::string infer_hybridization(const Molecule& m, int atom_index) {
    int neighbours = 0, doubles = 0, triples = 0, aromatic = 0;
    for (const auto& b : m.bonds) {
        if (b.begin != atom_index && b.end != atom_index) continue;
        ++neighbours;
        if (b.order == BondOrder::Double) ++doubles;
        else if (b.order == BondOrder::Triple) ++triples;
        else if (b.order == BondOrder::Aromatic) ++aromatic;
    }
    if (neighbours == 0) return "-";
    if (triples > 0 || doubles >= 2) return "sp";
    if (doubles == 1 || aromatic > 0) return "sp2";
    for (const auto& a : m.atoms)
        if (a.index == atom_index && a.is_aromatic) return "sp2";
    return "sp3";
}

namespace {
GeometryResult optimize_impl(const Molecule& mol,
                             const std::vector<std::array<double, 3>>* given);
}  // namespace

GeometryResult optimize_geometry(const Molecule& mol) { return optimize_impl(mol, nullptr); }

GeometryResult relax_geometry(const Molecule& mol,
                              const std::vector<std::array<double, 3>>& start) {
    if (start.size() != mol.atoms.size()) {
        GeometryResult out;
        out.detail = "start coordinate count does not match the molecule";
        return out;
    }
    return optimize_impl(mol, &start);
}

namespace {
GeometryResult optimize_impl(const Molecule& mol,
                             const std::vector<std::array<double, 3>>* given) {
    GeometryResult out;
    const std::size_t n = mol.atoms.size();
    if (n == 0) {
        out.detail = "no atoms to optimise";
        return out;
    }
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < n; ++i) slot[mol.atoms[i].index] = i;

    Model model;
    std::vector<std::vector<std::size_t>> adj(n);
    for (const auto& b : mol.bonds) {
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end() || ia->second == ib->second) {
            out.notes.push_back("bond " + std::to_string(b.begin) + "-" +
                                std::to_string(b.end) +
                                " references a missing atom - skipped");
            continue;
        }
        GeometryBond gb;
        gb.begin = b.begin;
        gb.end = b.end;
        gb.order = b.order;
        gb.ideal = reference_bond_length(mol.atoms[ia->second].element,
                                         mol.atoms[ib->second].element,
                                         b.order, &gb.source);
        if (gb.source.find("unknown element") != std::string::npos)
            out.notes.push_back("bond " + std::to_string(b.begin) + "-" +
                                std::to_string(b.end) + ": " + gb.source);
        out.bonds.push_back(gb);
        model.bonds.emplace_back(ia->second, ib->second);
        model.r0.push_back(gb.ideal);
        adj[ia->second].push_back(ib->second);
        adj[ib->second].push_back(ia->second);
    }

    // Atoms + hybridisation.
    for (std::size_t i = 0; i < n; ++i) {
        GeometryAtom ga;
        ga.index = mol.atoms[i].index;
        ga.element = mol.atoms[i].element;
        ga.hybridization = infer_hybridization(mol, ga.index);
        out.atoms.push_back(ga);
    }

    // Angle and planarity terms around every centre with >= 2 neighbours.
    for (std::size_t b = 0; b < n; ++b) {
        const auto& nb = adj[b];
        if (nb.size() < 2) continue;
        const double ideal = ideal_angle_degrees(out.atoms[b].hybridization);
        for (std::size_t x = 0; x < nb.size(); ++x)
            for (std::size_t y = x + 1; y < nb.size(); ++y)
                model.angles.push_back(
                    {nb[x], b, nb[y], std::cos(ideal / kRadToDeg), ideal});
        if (out.atoms[b].hybridization == "sp2" && nb.size() == 3)
            model.planes.push_back({b, nb[0], nb[1], nb[2]});
    }

    // Topological distances (BFS) for steric pairs and fragment detection.
    std::vector<std::vector<int>> topo(n, std::vector<int>(n, -1));
    for (std::size_t s = 0; s < n; ++s) {
        std::vector<std::size_t> queue = {s};
        topo[s][s] = 0;
        for (std::size_t q = 0; q < queue.size(); ++q) {
            const std::size_t u = queue[q];
            for (std::size_t v : adj[u])
                if (topo[s][v] < 0) {
                    topo[s][v] = topo[s][u] + 1;
                    queue.push_back(v);
                }
        }
    }
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            const int d = topo[i][j];
            if (d < 0)
                model.pairs.push_back({i, j, 3.5});  // separate fragments
            else if (d >= 3)
                model.pairs.push_back({i, j, 2.5});  // avoid steric clashes
        }

    // Deterministic start: the 2D drawing layout, scaled so the average
    // drawn bond is 1.5 A, plus a small out-of-plane offset per atom.
    const std::vector<Vec2> start = compute_layout(mol);
    const bool have_layout = start.size() == n;
    double mean_bond = 0.0;
    if (have_layout && !model.bonds.empty()) {
        for (const auto& [i, j] : model.bonds)
            mean_bond += std::hypot(start[i].x - start[j].x, start[i].y - start[j].y);
        mean_bond /= static_cast<double>(model.bonds.size());
    }
    const double scale = mean_bond > 1e-9 ? 1.5 / mean_bond : 1.0;
    std::vector<V3> p(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double sx = have_layout ? start[i].x * scale : 1.5 * static_cast<double>(i);
        const double sy = have_layout ? start[i].y * scale : 0.0;
        p[i] = {sx, sy, seed_z(i)};
    }
    // OSP-ENGINE-04: relax from supplied coordinates instead (conformer
    // starts). The force field has no torsion terms, so the supplied ring
    // pucker / rotamer is kept while bonds, angles and H positions heal.
    if (given)
        for (std::size_t i = 0; i < n; ++i) p[i] = {(*given)[i][0], (*given)[i][1], (*given)[i][2]};

    // FIRE minimiser (Bitzek et al., PRL 97, 170201, 2006): velocity-Verlet
    // with inertia that is reset whenever the motion goes uphill. Handles
    // the mix of stiff bond terms and soft ring-pucker modes far better
    // than steepest descent. Deterministic and bounded.
    std::vector<V3> g(n), vel(n);
    double e = energy_and_gradient(model, p, &g);
    double dt = 0.02, alpha = 0.1;
    int since_reset = 0;
    constexpr double kDtMax = 0.15, kFinc = 1.1, kFdec = 0.5, kAlpha0 = 0.1,
                     kFalpha = 0.99, kMaxMove = 0.1;
    constexpr int kNmin = 5, kMaxIter = 5000;
    int it = 0;
    bool converged = false;
    double e_checkpoint = e;
    for (; it < kMaxIter; ++it) {
        double gmax = 0.0;
        for (const V3& v : g)
            gmax = std::max({gmax, std::fabs(v.x), std::fabs(v.y), std::fabs(v.z)});
        // Converged: tiny gradient, or a residual energy so small that every
        // bond and angle sits within ~1e-4 A / 0.01 deg of its target (flat
        // quartic modes such as ring puckering otherwise crawl for ages).
        if (gmax < 1e-4 || (e < 1e-6 && gmax < 1e-2)) {
            converged = true;
            break;
        }
        // Stall check every 250 steps: a negligible energy change with an
        // already small gradient counts as converged.
        if (it > 0 && it % 250 == 0) {
            if (e_checkpoint - e < 1e-8 * (1.0 + std::fabs(e)) && gmax < 1e-2) {
                converged = true;
                break;
            }
            e_checkpoint = e;
        }
        // Power P = F . v with F = -g.
        double power = 0.0, vnorm = 0.0, fnorm = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            power -= dot(g[i], vel[i]);
            vnorm += dot(vel[i], vel[i]);
            fnorm += dot(g[i], g[i]);
        }
        vnorm = std::sqrt(vnorm);
        fnorm = std::sqrt(fnorm);
        if (power > 0.0) {
            const double mix = fnorm > 0.0 ? alpha * vnorm / fnorm : 0.0;
            for (std::size_t i = 0; i < n; ++i)
                vel[i] = vel[i] * (1.0 - alpha) - g[i] * mix;
            if (++since_reset > kNmin) {
                dt = std::min(dt * kFinc, kDtMax);
                alpha *= kFalpha;
            }
        } else {
            std::fill(vel.begin(), vel.end(), V3{});
            dt *= kFdec;
            alpha = kAlpha0;
            since_reset = 0;
        }
        for (std::size_t i = 0; i < n; ++i) {
            vel[i] = vel[i] - g[i] * dt;
            V3 move = vel[i] * dt;
            const double len = norm(move);
            if (len > kMaxMove) move = move * (kMaxMove / len);
            p[i] = p[i] + move;
        }
        e = energy_and_gradient(model, p, &g);
    }
    out.energy = e;
    out.iterations = it;
    out.converged = converged;

    // Centre, report coordinates, measured lengths and angles.
    V3 centre{};
    for (const V3& q : p) centre = centre + q;
    centre = centre * (1.0 / static_cast<double>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const V3 q = p[i] - centre;
        out.atoms[i].x = q.x;
        out.atoms[i].y = q.y;
        out.atoms[i].z = q.z;
    }
    double sb = 0.0;
    for (std::size_t k = 0; k < model.bonds.size(); ++k) {
        const auto [i, j] = model.bonds[k];
        out.bonds[k].length = norm(p[i] - p[j]);
        const double d = out.bonds[k].length - out.bonds[k].ideal;
        sb += d * d;
    }
    double sa = 0.0;
    for (const auto& t : model.angles) {
        const V3 u = p[t.a] - p[t.b], v = p[t.c] - p[t.b];
        const double cs = std::clamp(dot(u, v) / (norm(u) * norm(v)), -1.0, 1.0);
        GeometryAngle ga;
        ga.a = mol.atoms[t.a].index;
        ga.centre = mol.atoms[t.b].index;
        ga.c = mol.atoms[t.c].index;
        ga.degrees = std::acos(cs) * kRadToDeg;
        ga.ideal = t.ideal_deg;
        sa += (ga.degrees - ga.ideal) * (ga.degrees - ga.ideal);
        out.angles.push_back(ga);
    }
    if (!model.bonds.empty())
        out.rms_bond_error = std::sqrt(sb / static_cast<double>(model.bonds.size()));
    if (!model.angles.empty())
        out.rms_angle_error = std::sqrt(sa / static_cast<double>(model.angles.size()));

    // 2D projection onto the best-fit plane, oriented deterministically.
    if (n == 1) {
        out.layout2d = {Vec2{0.0, 0.0}};
    } else {
        auto [e1, e2] = principal_axes(p, centre);
        // Orientation: first atom on the left half, second axis upwards
        // from the first atom.
        if (dot(p[0] - centre, e1) > 0.0) e1 = e1 * -1.0;
        if (dot(p[0] - centre, e2) > 0.0) e2 = e2 * -1.0;
        for (std::size_t i = 0; i < n; ++i) {
            const V3 q = p[i] - centre;
            out.layout2d.push_back(Vec2{dot(q, e1), dot(q, e2)});
        }
    }
    out.ok = true;
    std::ostringstream os;
    os << (converged ? "converged" : "stopped") << " after " << it
       << " steps; rms bond deviation " << std::fixed << std::setprecision(3)
       << out.rms_bond_error << " A, rms angle deviation " << std::setprecision(1)
       << out.rms_angle_error << " deg";
    out.detail = os.str();
    return out;
}
}  // namespace

GeometryResult measure_geometry(const Molecule& mol,
                                const std::vector<std::array<double, 3>>& xyz) {
    GeometryResult out;
    const std::size_t n = mol.atoms.size();
    if (n == 0 || xyz.size() != n) {
        out.detail = "coordinate count does not match the molecule";
        return out;
    }
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < n; ++i) slot[mol.atoms[i].index] = i;
    std::vector<V3> p(n);
    for (std::size_t i = 0; i < n; ++i) p[i] = {xyz[i][0], xyz[i][1], xyz[i][2]};
    V3 centre{};
    for (const V3& q : p) centre = centre + q;
    centre = centre * (1.0 / static_cast<double>(n));
    std::vector<std::vector<std::size_t>> adj(n);
    for (std::size_t i = 0; i < n; ++i) {
        GeometryAtom ga;
        ga.index = mol.atoms[i].index;
        ga.element = mol.atoms[i].element;
        ga.hybridization = infer_hybridization(mol, ga.index);
        ga.x = p[i].x - centre.x;
        ga.y = p[i].y - centre.y;
        ga.z = p[i].z - centre.z;
        out.atoms.push_back(ga);
    }
    double sb = 0.0;
    for (const auto& b : mol.bonds) {
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end() || ia->second == ib->second) continue;
        GeometryBond gb;
        gb.begin = b.begin;
        gb.end = b.end;
        gb.order = b.order;
        gb.ideal = reference_bond_length(mol.atoms[ia->second].element,
                                         mol.atoms[ib->second].element, b.order, &gb.source);
        gb.length = norm(p[ia->second] - p[ib->second]);
        sb += (gb.length - gb.ideal) * (gb.length - gb.ideal);
        out.bonds.push_back(gb);
        adj[ia->second].push_back(ib->second);
        adj[ib->second].push_back(ia->second);
    }
    double sa = 0.0;
    for (std::size_t b = 0; b < n; ++b) {
        const auto& nb = adj[b];
        const double ideal = ideal_angle_degrees(out.atoms[b].hybridization);
        for (std::size_t x = 0; x < nb.size(); ++x)
            for (std::size_t y = x + 1; y < nb.size(); ++y) {
                const V3 u = p[nb[x]] - p[b], v = p[nb[y]] - p[b];
                const double cs = std::clamp(dot(u, v) / (norm(u) * norm(v)), -1.0, 1.0);
                GeometryAngle ga;
                ga.a = mol.atoms[nb[x]].index;
                ga.centre = mol.atoms[b].index;
                ga.c = mol.atoms[nb[y]].index;
                ga.degrees = std::acos(cs) * kRadToDeg;
                ga.ideal = ideal;
                sa += (ga.degrees - ideal) * (ga.degrees - ideal);
                out.angles.push_back(ga);
            }
    }
    if (!out.bonds.empty())
        out.rms_bond_error = std::sqrt(sb / static_cast<double>(out.bonds.size()));
    if (!out.angles.empty())
        out.rms_angle_error = std::sqrt(sa / static_cast<double>(out.angles.size()));
    if (n == 1) {
        out.layout2d = {Vec2{0.0, 0.0}};
    } else {
        auto [e1, e2] = principal_axes(p, centre);
        if (dot(p[0] - centre, e1) > 0.0) e1 = e1 * -1.0;
        if (dot(p[0] - centre, e2) > 0.0) e2 = e2 * -1.0;
        for (std::size_t i = 0; i < n; ++i) {
            const V3 q = p[i] - centre;
            out.layout2d.push_back(Vec2{dot(q, e1), dot(q, e2)});
        }
    }
    out.ok = true;
    out.converged = true;
    out.detail = "measured from supplied coordinates";
    return out;
}

std::vector<Rotor> find_rotors(const Molecule& m) {
    std::vector<Rotor> out;
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) slot[m.atoms[i].index] = i;
    const std::size_t n = m.atoms.size();
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> adj(n);  // (nbr, bond)
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const auto ia = slot.find(m.bonds[bi].begin), ib = slot.find(m.bonds[bi].end);
        if (ia == slot.end() || ib == slot.end() || ia->second == ib->second) continue;
        adj[ia->second].push_back({ib->second, bi});
        adj[ib->second].push_back({ia->second, bi});
    }
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const Bond& b = m.bonds[bi];
        if (b.order != BondOrder::Single) continue;
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end()) continue;
        const std::size_t a = ia->second, c = ib->second;
        if (adj[a].size() < 2 || adj[c].size() < 2) continue;
        // Moving side: everything reachable from c without this bond.
        std::vector<bool> seen(n, false);
        std::vector<std::size_t> stack = {c};
        seen[c] = true;
        bool ring = false;
        while (!stack.empty()) {
            const std::size_t u = stack.back();
            stack.pop_back();
            for (const auto& [v, vb] : adj[u]) {
                if (vb == bi) continue;
                if (v == a) ring = true;
                if (!seen[v]) {
                    seen[v] = true;
                    stack.push_back(v);
                }
            }
        }
        if (ring) continue;
        // Choose the smaller side to move; skip symmetric XH3 tops.
        std::vector<std::size_t> moving;
        for (std::size_t i = 0; i < n; ++i)
            if (seen[i]) moving.push_back(i);
        int fixed_end = b.begin, moving_end = b.end;
        std::size_t pivot = c;
        if (moving.size() * 2 > n) {
            std::vector<std::size_t> other;
            for (std::size_t i = 0; i < n; ++i)
                if (!seen[i]) other.push_back(i);
            moving = other;
            std::swap(fixed_end, moving_end);
            pivot = a;
        }
        auto count = [&](std::size_t atom, int& h, int& other) {
            h = other = 0;
            for (const auto& [v, vb] : adj[atom]) {
                if (vb == bi) continue;
                if (m.atoms[v].element == "H") ++h;
                else ++other;
            }
        };
        int h_neighbours = 0, other_neighbours = 0, h_fixed = 0, other_fixed = 0;
        count(pivot, h_neighbours, other_neighbours);
        count(pivot == c ? a : c, h_fixed, other_fixed);
        // A symmetric XH3 top on either end (methyl, NH3+) gives no new shape.
        if ((other_neighbours == 0 && h_neighbours >= 3) || (other_fixed == 0 && h_fixed >= 3))
            continue;
        Rotor r;
        r.bond = static_cast<int>(bi);
        r.begin = fixed_end;
        r.end = moving_end;
        r.moving = moving;
        r.steps = (other_neighbours == 0 && h_neighbours == 1) ? 6 : 3;  // O-H, N-H, S-H
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<std::vector<std::size_t>> find_rings(const Molecule& m, std::size_t max_size) {
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) slot[m.atoms[i].index] = i;
    const std::size_t n = m.atoms.size();
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> adj(n);
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const auto ia = slot.find(m.bonds[bi].begin), ib = slot.find(m.bonds[bi].end);
        if (ia == slot.end() || ib == slot.end() || ia->second == ib->second) continue;
        adj[ia->second].push_back({ib->second, bi});
        adj[ib->second].push_back({ia->second, bi});
    }
    std::vector<std::vector<std::size_t>> rings;
    std::set<std::vector<std::size_t>> seen;
    for (std::size_t bi = 0; bi < m.bonds.size(); ++bi) {
        const auto ia = slot.find(m.bonds[bi].begin), ib = slot.find(m.bonds[bi].end);
        if (ia == slot.end() || ib == slot.end()) continue;
        const std::size_t u = ia->second, v = ib->second;
        // Shortest path u -> v avoiding this bond closes the smallest ring.
        std::vector<long> prev(n, -1);
        std::vector<std::size_t> q = {u};
        prev[u] = static_cast<long>(u);
        for (std::size_t k = 0; k < q.size() && prev[v] < 0; ++k)
            for (const auto& [w, wb] : adj[q[k]])
                if (wb != bi && prev[w] < 0) {
                    prev[w] = static_cast<long>(q[k]);
                    q.push_back(w);
                }
        if (prev[v] < 0) continue;
        std::vector<std::size_t> ring;
        for (std::size_t x = v; x != u; x = static_cast<std::size_t>(prev[x])) ring.push_back(x);
        ring.push_back(u);
        if (ring.size() > max_size) continue;
        std::vector<std::size_t> key = ring;
        std::sort(key.begin(), key.end());
        if (seen.insert(key).second) rings.push_back(ring);
    }
    return rings;
}

std::vector<RingPucker> find_flexible_rings(const Molecule& m) {
    std::vector<RingPucker> out;
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) slot[m.atoms[i].index] = i;
    const std::size_t n = m.atoms.size();
    std::vector<std::vector<std::size_t>> adj(n);
    std::map<std::pair<std::size_t, std::size_t>, BondOrder> order;
    for (const auto& b : m.bonds) {
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end()) continue;
        adj[ia->second].push_back(ib->second);
        adj[ib->second].push_back(ia->second);
        order[std::minmax(ia->second, ib->second)] = b.order;
    }
    for (const auto& ring : find_rings(m)) {
        const std::size_t k = ring.size();
        if (k < 5) continue;
        bool aromatic = false;
        for (std::size_t i = 0; i < k; ++i) {
            const auto it = order.find(std::minmax(ring[i], ring[(i + 1) % k]));
            if (it != order.end() && it->second == BondOrder::Aromatic) aromatic = true;
            if (m.atoms[ring[i]].is_aromatic) aromatic = true;
        }
        if (aromatic) continue;
        RingPucker rp;
        rp.ring = ring;
        // Carry every non-ring atom with the nearest ring atom (BFS from all
        // ring atoms at once, never crossing this ring).
        std::vector<long> owner(n, -1);
        std::vector<std::size_t> q;
        for (std::size_t i = 0; i < k; ++i) {
            owner[ring[i]] = static_cast<long>(i);
            q.push_back(ring[i]);
        }
        for (std::size_t h = 0; h < q.size(); ++h)
            for (std::size_t w : adj[q[h]])
                if (owner[w] < 0) {
                    owner[w] = owner[q[h]];
                    q.push_back(w);
                }
        rp.carried.assign(k, {});
        for (std::size_t a = 0; a < n; ++a)
            if (owner[a] >= 0) rp.carried[static_cast<std::size_t>(owner[a])].push_back(a);
        rp.patterns.push_back({});
        rp.names.push_back("as built");
        auto add = [&](std::vector<double> p, std::string name) {
            rp.patterns.push_back(std::move(p));
            rp.names.push_back(std::move(name));
        };
        auto alternating = [&](double h, double sign) {
            std::vector<double> p(k);
            for (std::size_t i = 0; i < k; ++i) p[i] = (i % 2 == 0 ? h : -h) * sign;
            if (k % 2 == 1) p[k - 1] = 0.0;  // odd rings: one atom stays in plane
            return p;
        };
        if (k == 6) {
            add(alternating(0.25, 1.0), "chair");
            add(alternating(0.25, -1.0), "flipped chair");
            for (std::size_t s = 0; s < 3; ++s)
                for (double sign : {1.0, -1.0}) {
                    std::vector<double> p(k, 0.0);
                    p[s] = p[s + 3] = 0.5 * sign;
                    add(p, "boat " + std::to_string(s + 1) + "/" + std::to_string(s + 4));
                }
        } else if (k == 5) {
            for (std::size_t s = 0; s < k; ++s)
                for (double sign : {1.0, -1.0}) {
                    std::vector<double> p(k, 0.0);
                    p[s] = 0.45 * sign;
                    add(p, "envelope " + std::to_string(s + 1) + (sign > 0 ? " up" : " down"));
                }
        } else {
            add(alternating(0.3, 1.0), "crown");
            add(alternating(0.3, -1.0), "flipped crown");
            for (std::size_t s = 0; s < k; ++s)
                for (double sign : {1.0, -1.0}) {
                    std::vector<double> p(k, 0.0);
                    p[s] = 0.5 * sign;
                    add(p, "corner " + std::to_string(s + 1) + (sign > 0 ? " up" : " down"));
                }
        }
        out.push_back(std::move(rp));
    }
    return out;
}

namespace {

// Move ring atoms (with what they carry) to a pucker pattern's offsets.
void apply_pucker(std::vector<std::array<double, 3>>& p, const RingPucker& rp, std::size_t pat) {
    if (pat == 0 || pat >= rp.patterns.size()) return;
    const std::size_t k = rp.ring.size();
    std::array<double, 3> c{0, 0, 0};
    for (std::size_t i : rp.ring)
        for (int d = 0; d < 3; ++d) c[d] += p[i][d] / static_cast<double>(k);
    // Newell normal of the ring polygon.
    std::array<double, 3> nrm{0, 0, 0};
    for (std::size_t i = 0; i < k; ++i) {
        const auto& a = p[rp.ring[i]];
        const auto& b = p[rp.ring[(i + 1) % k]];
        nrm[0] += (a[1] - b[1]) * (a[2] + b[2]);
        nrm[1] += (a[2] - b[2]) * (a[0] + b[0]);
        nrm[2] += (a[0] - b[0]) * (a[1] + b[1]);
    }
    const double len = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
    if (len < 1e-9) return;
    for (double& x : nrm) x /= len;
    for (std::size_t i = 0; i < k; ++i) {
        const auto& a = p[rp.ring[i]];
        const double now = (a[0] - c[0]) * nrm[0] + (a[1] - c[1]) * nrm[1] + (a[2] - c[2]) * nrm[2];
        const double shift = rp.patterns[pat][i] - now;
        for (std::size_t s : rp.carried[i])
            for (int d = 0; d < 3; ++d) p[s][d] += shift * nrm[d];
    }
}

}  // namespace

std::vector<std::vector<std::array<double, 3>>> conformer_starts(
    const Molecule& m, const std::vector<std::array<double, 3>>& base, int max_starts,
    std::vector<Rotor>* rotors_out, std::vector<RingPucker>* rings_out) {
    std::vector<std::vector<std::array<double, 3>>> out;
    if (base.size() != m.atoms.size() || base.empty()) return out;
    out.push_back(base);
    const std::vector<Rotor> rotors = find_rotors(m);
    const std::vector<RingPucker> rings = find_flexible_rings(m);
    if (rotors_out) *rotors_out = rotors;
    if (rings_out) *rings_out = rings;
    if ((rotors.empty() && rings.empty()) || max_starts <= 1) return out;
    std::map<int, std::size_t> slot;
    for (std::size_t i = 0; i < m.atoms.size(); ++i) slot[m.atoms[i].index] = i;

    // Pairs three or more bonds apart, for the clash filter.
    const std::size_t n = m.atoms.size();
    std::vector<std::vector<std::size_t>> adj(n);
    for (const auto& b : m.bonds) {
        const auto ia = slot.find(b.begin), ib = slot.find(b.end);
        if (ia == slot.end() || ib == slot.end()) continue;
        adj[ia->second].push_back(ib->second);
        adj[ib->second].push_back(ia->second);
    }
    std::vector<std::pair<std::size_t, std::size_t>> far_pairs;
    for (std::size_t s = 0; s < n; ++s) {
        std::vector<int> d(n, -1);
        std::vector<std::size_t> q = {s};
        d[s] = 0;
        for (std::size_t k = 0; k < q.size(); ++k)
            for (std::size_t v : adj[q[k]])
                if (d[v] < 0) {
                    d[v] = d[q[k]] + 1;
                    q.push_back(v);
                }
        for (std::size_t t = s + 1; t < n; ++t)
            if (d[t] < 0 || d[t] >= 3) far_pairs.push_back({s, t});
    }
    auto clashes = [&](const std::vector<std::array<double, 3>>& p) {
        for (const auto& [i, j] : far_pairs) {
            const double dx = p[i][0] - p[j][0], dy = p[i][1] - p[j][1], dz = p[i][2] - p[j][2];
            if (dx * dx + dy * dy + dz * dz < 0.49) return true;
        }
        return false;
    };
    auto rotate = [&](std::vector<std::array<double, 3>>& p, const Rotor& r, double angle) {
        const auto& o = p[slot.at(r.begin)];
        const auto& e = p[slot.at(r.end)];
        double ax = e[0] - o[0], ay = e[1] - o[1], az = e[2] - o[2];
        const double len = std::sqrt(ax * ax + ay * ay + az * az);
        if (len < 1e-9) return;
        ax /= len;
        ay /= len;
        az /= len;
        const double cs = std::cos(angle), sn = std::sin(angle);
        const std::array<double, 3> origin = e;
        for (std::size_t k : r.moving) {
            const double vx = p[k][0] - origin[0], vy = p[k][1] - origin[1],
                         vz = p[k][2] - origin[2];
            const double d = ax * vx + ay * vy + az * vz;
            // Rodrigues rotation about the bond axis through `end`.
            const double cx = ay * vz - az * vy, cy = az * vx - ax * vz, cz = ax * vy - ay * vx;
            p[k][0] = origin[0] + vx * cs + cx * sn + ax * d * (1 - cs);
            p[k][1] = origin[1] + vy * cs + cy * sn + ay * d * (1 - cs);
            p[k][2] = origin[2] + vz * cs + cz * sn + az * d * (1 - cs);
        }
    };
    // Dimensions: one per ring (pattern count) then one per rotor (steps).
    std::vector<int> sizes;
    for (const auto& r : rings) sizes.push_back(static_cast<int>(r.patterns.size()));
    for (const auto& r : rotors) sizes.push_back(r.steps);
    auto build = [&](const std::vector<int>& pick) {
        std::vector<std::array<double, 3>> p = base;
        for (std::size_t r = 0; r < rings.size(); ++r)
            apply_pucker(p, rings[r], static_cast<std::size_t>(pick[r]));
        for (std::size_t r = 0; r < rotors.size(); ++r) {
            const int step = pick[rings.size() + r];
            if (step != 0) rotate(p, rotors[r], 2.0 * kPi * step / rotors[r].steps);
        }
        return p;
    };
    std::set<std::vector<int>> used;
    used.insert(std::vector<int>(sizes.size(), 0));
    auto try_pick = [&](const std::vector<int>& pick) {
        if (static_cast<int>(out.size()) >= max_starts || !used.insert(pick).second) return;
        auto p = build(pick);
        if (!clashes(p)) out.push_back(std::move(p));
    };
    double total = 1.0;
    for (int sz : sizes) total *= sz;
    if (total <= static_cast<double>(max_starts)) {
        for (long long c = 1; c < static_cast<long long>(total); ++c) {
            std::vector<int> pick(sizes.size(), 0);
            long long rest = c;
            for (std::size_t d = 0; d < sizes.size(); ++d) {
                pick[d] = static_cast<int>(rest % sizes[d]);
                rest /= sizes[d];
            }
            try_pick(pick);
        }
        return out;
    }
    // Too many to enumerate: every single change first (each ring pattern,
    // each rotor step), then a deterministic sample of mixtures.
    for (std::size_t d = 0; d < sizes.size(); ++d)
        for (int v = 1; v < sizes[d]; ++v) {
            std::vector<int> pick(sizes.size(), 0);
            pick[d] = v;
            try_pick(pick);
        }
    std::uint64_t lcg = 0x9E3779B97F4A7C15ull;
    for (int attempt = 0; attempt < max_starts * 8 && static_cast<int>(out.size()) < max_starts;
         ++attempt) {
        std::vector<int> pick(sizes.size(), 0);
        for (std::size_t d = 0; d < sizes.size(); ++d) {
            lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
            pick[d] = static_cast<int>((lcg >> 33) % static_cast<std::uint64_t>(sizes[d]));
        }
        try_pick(pick);
    }
    return out;
}

std::string geometry_to_xyz(const GeometryResult& g, std::string_view comment) {
    std::ostringstream os;
    os << g.atoms.size() << "\n";
    std::string c(comment);
    for (char& ch : c)
        if (ch == '\n' || ch == '\r') ch = ' ';
    os << c << "\n" << std::fixed << std::setprecision(6);
    for (const auto& a : g.atoms) {
        std::string e = a.element == "*" ? "C" : a.element;
        if (!e.empty() && e[0] >= 'a' && e[0] <= 'z') e[0] = static_cast<char>(e[0] - 32);
        os << e << " " << a.x << " " << a.y << " " << a.z << "\n";
    }
    return os.str();
}

std::string format_geometry(const GeometryResult& g) {
    std::ostringstream os;
    if (!g.ok) {
        os << "geometry: " << g.detail << "\n";
        return os.str();
    }
    os << "geometry: " << g.detail << "\n";
    os << std::fixed;
    for (const auto& b : g.bonds)
        os << "  bond a" << b.begin << "-a" << b.end << " " << order_symbol(b.order)
           << "  " << std::setprecision(3) << b.length << " A (target "
           << std::setprecision(2) << b.ideal << ", " << b.source << ")\n";
    for (const auto& a : g.angles)
        os << "  angle a" << a.a << "-a" << a.centre << "-a" << a.c << "  "
           << std::setprecision(1) << a.degrees << " deg (target " << a.ideal
           << ")\n";
    for (const auto& note : g.notes) os << "  note: " << note << "\n";
    return os.str();
}

std::string_view geometry_provenance() noexcept {
    return "osp-geometry-v1 (OSP-UI-02): reference bond lengths (CRC/Allen "
           "1987 averages) + Cordero 2008 covalent radii with Pauling order "
           "correction, hybridisation angles (sp 180, sp2 120, sp3 109.47), "
           "minimised with a small deterministic force field; heavy atoms as "
           "drawn (no implicit H) - an estimate, not a quantum-chemical result";
}

}  // namespace osp
