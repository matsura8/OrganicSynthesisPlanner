# Organic Synthesis Planner - reaction classes for the computed-descriptor
# yield models (OSP-RXN-02). See docs/REACTION-COMPUTE-MODEL.md.
# SPDX-License-Identifier: Apache-2.0
"""Reaction classes: which ORD transformation they come from, how to find the
reacting atom in each reactant, and the small fragment that leaves.

Roles: "nu" is the nucleophile (amine, phenol, boronic acid partner) and "el"
the electrophile (acid, aryl/alkyl halide). Each SMARTS marks the reacting
atom with map number 1; a reactant is used only when its SMARTS matches once.
"template" is a reaction SMARTS (electrophile.nucleophile>>product) used by
assess.py to generate the product of a candidate reaction.
"""

CLASSES = {
    "amide": {
        "gain": ["amide"], "loss": ["carboxylic_acid", "primary_amine"],
        "el": "[CX3:1](=O)[OX2H1]",                       # acid carbonyl C
        "nu": "[NX3;H2;!$(NC=[O,S,N]);!$(Na):1][CX4]",    # primary amine N
        "leaving": "O",                                   # water
        "template": "[CX3:1](=[O:2])[OX2H1].[NX3;H2;!$(NC=[O,S,N]);!$(Na):3][CX4:4]>>[C:1](=[O:2])[N:3][C:4]",
        "label": "carboxylic acid + primary amine -> amide",
    },
    "suzuki": {
        "gain": ["biaryl"], "loss": ["aryl_bromide", "boronic"],
        "el": "[c:1]Br",                                  # C-Br carbon
        "nu": "[c,C:1][BX3]([OX2])[OX2]",                  # C-B carbon
        "leaving": "OB(O)Br",
        "template": "[c:1]Br.[c,C:2][BX3]([OX2])[OX2]>>[c:1]-[*:2]",
        "label": "aryl bromide + boronic acid -> biaryl (Suzuki)",
    },
    "snar_cn": {
        "gain": ["aniline"], "loss": ["aryl_chloride", "secondary_amine"],
        "el": "[c:1]Cl",
        "nu": "[NX3;H1;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4]):1]([CX4])[CX4]",
        "leaving": "Cl",
        "template": "[c:1]Cl.[NX3;H1;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4]):2]([CX4:3])[CX4:4]>>[c:1][N:2]([C:3])[C:4]",
        "label": "aryl chloride + secondary amine -> aryl amine (SNAr/Buchwald)",
    },
    "williamson": {
        "gain": ["ether"], "loss": ["alkyl_bromide", "phenol"],
        "el": "[CX4:1]Br",
        "nu": "c[OX2H:1]",
        "leaving": "Br",
        "template": "[CX4:1]Br.[c:2][OX2H:3]>>[C:1][O:3][c:2]",
        "label": "alkyl bromide + phenol -> aryl ether (Williamson)",
    },
    "n_alkyl": {
        "gain": ["tertiary_amine"], "loss": ["alkyl_bromide", "secondary_amine"],
        "el": "[CX4:1]Br",
        "nu": "[NX3;H1;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4]):1]([CX4])[CX4]",
        "leaving": "Br",
        "template": "[CX4:1]Br.[NX3;H1;!$(NC=[O,S,N]);!$(N-a);!$(N-[SX4]):2]([CX4:3])[CX4:4]>>[C:1][N:2]([C:3])[C:4]",
        "label": "alkyl bromide + secondary amine -> tertiary amine (N-alkylation)",
    },
}

# Elements GFN2-xTB handles well and that keep the sample organic.
ALLOWED_ELEMENTS = {"H", "B", "C", "N", "O", "F", "S", "Cl", "Br"}
MAX_HEAVY_ATOMS = 30
HIGH_YIELD = 80.0   # "high yield" threshold, percent
LOW_YIELD = 50.0    # sampled low-yield examples are below this
