#!/usr/bin/env python3
"""Régénère sbx_prefix.h : un « #define nom sbx_nom » par nom global de LiquidFun/Box2D.

Les archives statiques des moteurs embarquent ce Box2D. Sans préfixe, l'éditeur de
liens d'un jeu qui a son propre Box2D résout les noms du jeu sur ces objets (ou
l'inverse). L'en-tête est inclus de force (option -include) dans les sources du
fournisseur et dans les moteurs qui s'en servent ; les sources restent intactes.

Usage : python3 prefix.py   (depuis ce dossier, après une mise à jour de Box2D/)
"""
import pathlib
import re

ici = pathlib.Path(__file__).parent
noms, macros = set(), set()
for f in sorted((ici / "Box2D").rglob("*")):
    if f.suffix not in (".h", ".cpp", ".inl"):
        continue
    texte = f.read_text(errors="replace")
    noms.update(re.findall(r"\bb2[A-Za-z_0-9]+\b", texte))
    macros.update(re.findall(r"^[ \t]*#[ \t]*define[ \t]+(b2[A-Za-z_0-9]+)", texte, re.M))
# Noms globaux du fournisseur qui ne commencent pas par b2.
noms.update({"FixtureParticleSet", "GrowParticleContactBuffer", "systemGetTimeFunc", "validate"})
lignes = [
    "/* Généré par prefix.py : ne pas modifier. Préfixe les noms globaux du Box2D",
    " * embarqué (LiquidFun 1.1.0) pour qu'ils ne se mêlent pas à ceux d'un jeu. */",
    "#ifndef SBX_LIQUIDFUN_PREFIX_H",
    "#define SBX_LIQUIDFUN_PREFIX_H",
]
lignes += [f"#define {n} sbx_{n}" for n in sorted(noms - macros)]
lignes.append("#endif")
(ici / "sbx_prefix.h").write_text("\n".join(lignes) + "\n")
print(len(noms - macros), "noms préfixés")
