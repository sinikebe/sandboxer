"""Vérifie le rapport copié par le bouton Mesurer dans une session X11 isolée."""
import csv
import itertools
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from interactions_interface import verifier_interactions


CLIMATS = ("pixel", "zone8", "zone16")
POSES = ("reference", "locales")
CONFIGS = {
    (climat, pose): "principal" if (climat, pose) == ("pixel", "reference")
    else f"principal:climat={climat}+poses={pose}"
    for climat, pose in itertools.product(CLIMATS, POSES)
}


def couples_attendus(banc, scene="confluence"):
    dimensions = {}
    for ligne in subprocess.check_output([banc, "--liste"], text=True).splitlines():
        champs = ligne.split()
        if champs[0] == "modele":
            dimensions[champs[1]] = []
        elif champs[0] == "reglage":
            _, moteur, reglage, _, *valeurs = champs
            dimensions[moteur].append([f"{reglage}={v}" for v in valeurs])
    assert dimensions == {"principal": [[f"climat={c}" for c in CLIMATS],
                                       [f"poses={p}" for p in POSES]]}, dimensions
    return {
        (" ".join((moteur, *valeurs)), scene, mode)
        for moteur, axes in dimensions.items()
        for valeurs in itertools.product(*axes)
        for taille in range(4)
        for choix in itertools.combinations(("absorption", "empreintes", "cycle-eau"), taille)
        for mode in ["+".join(choix) or "temoin"]
    }


def lignes(rapport):
    table = next(bloc for bloc in rapport.split("\n\n") if bloc.startswith("moteur\t"))
    return list(csv.DictReader(table.splitlines(), delimiter="\t"))


def verifier_reglages(rapport):
    """Chaque scène et combinaison doit couvrir les six réglages, sans changer la physique d'une pose."""
    groupes = {}
    for ligne in lignes(rapport):
        cle = (ligne["scène"], ligne["interactions"])
        par_moteur = groupes.setdefault(cle, {})
        identifiant = ligne["moteur"]
        assert identifiant not in par_moteur, (cle, identifiant)
        par_moteur[identifiant] = {
            k: v for k, v in ligne.items() if not k.endswith(" ms")
            and k not in ("moteur", "réglages", "mémoire résidente Kio")
        }
    assert groupes
    for cle, valeurs in groupes.items():
        assert valeurs.keys() == set(CONFIGS.values()), (cle, valeurs.keys())
        for climat in CLIMATS:
            ref, locales = (valeurs[CONFIGS[climat, pose]] for pose in POSES)
            assert ref == locales, (cle, climat, ref, locales)
            if "cycle-eau" not in cle[1]:
                assert ref == valeurs["principal"], (cle, climat)


def empreintes(rapport, attendus):
    resultat = {}
    for ligne in lignes(rapport):
        couple = (ligne["réglages"], ligne["scène"], ligne["interactions"])
        assert couple not in resultat, f"Ligne en double {couple}"
        assert re.fullmatch(r"[0-9a-f]{8}", ligne["empreinte"]), ligne
        debut, fin = (int(ligne[f"eau retenue {moment}"]) for moment in ("début", "fin"))
        actives = ligne["interactions"].split("+")
        cycle = "cycle-eau" in actives
        def total(moment):
            stocks = ["eau libre", "eau retenue"] + (["vapeur", "condensat"] if cycle else [])
            return sum(int(ligne[f"{stock} {moment}"]) for stock in stocks)
        assert total("début") == total("fin"), ligne
        if cycle:
            assert ligne["air sec début"] == ligne["air sec fin"], ligne
            for flux in ("évaporation eau libre", "évaporation pores", "condensation", "pluie déposée"):
                assert int(ligne[flux]) > 0, (flux, ligne)
            interne = sum(int(ligne["Δ cycle " + forme]) for forme in ("pesanteur", "cinétique", "surface", "thermique", "latent"))
            fourni = sum(int(ligne[flux]) for flux in ("chaleur imposée", "travail extérieur cycle", "énergie entrante"))
            assert interne == fourni - int(ligne["énergie sortante"]), ligne
        else:
            assert ligne["vapeur fin"] == ligne["pluie déposée"] == "-", ligne
            assert (fin > debut) == ("absorption" in actives), ligne
        assert (int(ligne["segments d’appui"]) > 0) == ("empreintes" in actives), ligne
        travail = float(ligne["travail des appuis"])
        assert math.isfinite(travail) and ("empreintes" in actives or travail == 0), ligne
        if "empreintes" in actives and travail == 0:
            assert "travail net nul" in ligne["remarque"], ligne
        energies = [float(ligne[f"Δ {forme}"]) for forme in ("pesanteur", "cinétique", "surface", "thermique")]
        assert all(math.isfinite(e) for e in energies), ligne
        if not cycle:
            assert (energies[2] < 0) == ("absorption" in actives), ligne
        resultat[couple] = {k: v for k, v in ligne.items() if not k.endswith(" ms")}
    assert resultat.keys() == attendus, f"Couples manquants ou inattendus {resultat.keys() ^ attendus}"
    return resultat


def attendre_fichier(application, dossier, motif, delai=90):
    fin = time.monotonic() + delai
    while not any(dossier.glob(motif)):
        if application.poll() is not None:
            raise RuntimeError(f"L’application a quitté avec le code {application.returncode}")
        if time.monotonic() >= fin:
            raise TimeoutError(f"Le fichier {motif} n’est pas apparu")
        time.sleep(0.1)


def lire_presse_papiers(application, fichier):
    # SDL peut avoir enregistré le fichier avant que le serveur X11 ait reçu
    # son changement de propriétaire de la sélection. Lire la vraie sélection.
    fin = time.monotonic() + 10
    probleme = "le presse-papiers est vide"
    while (restant := fin - time.monotonic()) > 0:
        if application.poll() is not None:
            raise RuntimeError(f"L’application a quitté avec le code {application.returncode}")
        try:
            lecture = subprocess.run(
                ["xclip", "-selection", "clipboard", "-target", "UTF8_STRING", "-out"],
                capture_output=True, timeout=min(2, restant),
            )
        except subprocess.TimeoutExpired:
            probleme = "le serveur X11 ne répond pas"
        else:
            if lecture.returncode == 0 and lecture.stdout and lecture.stdout == fichier.read_bytes():
                return lecture.stdout.decode("utf-8")
            probleme = lecture.stderr.decode(errors="replace").strip() or "le contenu diffère du rapport enregistré"
        time.sleep(0.1)
    raise TimeoutError(f"Lecture du rapport complet dans le presse-papiers impossible ({probleme})")


def rapport_bouton(executable, dossier):
    application = subprocess.Popen(
        [executable, "--taille", "320X180", "--fils", "1", "--moteur",
         "principal", "--scene", "personnages",
         "--donnees", dossier, "--temoin", dossier / "pret"],
        env=dict(os.environ, SDL_VIDEODRIVER="x11", SDL_RENDER_DRIVER="software"),
        stdout=subprocess.DEVNULL,
    )
    try:
        attendre_fichier(application, dossier, "pret")
        fenetre = subprocess.check_output(
            ["xdotool", "search", "--onlyvisible", "--name", "^Sandboxer$"], text=True
        ).strip()
        verifier_interactions(fenetre)
        # Centre du bouton Mesurer dans la fenêtre initiale de 1280 × 760.
        subprocess.run(["xdotool", "mousemove", "--window", fenetre, "695", "22", "click", "1"], check=True)
        # La mesure porte sur Confluence, même quand la scène Personnages est affichée.
        attendre_fichier(application, dossier, "rapports/banc-*.txt", delai=1800)
        fichier, = (dossier / "rapports").glob("banc-*.txt")
        confluence = lire_presse_papiers(application, fichier)
        fichier.unlink()
        # Bouton Banc climat sur la deuxième rangée. Son essai est indépendant
        # de la taille et des interactions de la scène affichée.
        subprocess.run(["xdotool", "mousemove", "--window", fenetre, "780", "58", "click", "1"], check=True)
        attendre_fichier(application, dossier, "rapports/banc-*.txt", delai=1800)
        fichier, = (dossier / "rapports").glob("banc-*.txt")
        return confluence, lire_presse_papiers(application, fichier)
    finally:
        application.terminate()
        application.wait(timeout=10)


def echelle_cycle(rapport):
    mesures = lignes(rapport)
    assert len(mesures) == 54 and "54 lignes attendues, 0 manquantes" in rapport
    verifier_reglages(rapport)
    relevé = {}
    for moteur in CONFIGS.values():
        resultats = {r["scène"]: r for r in mesures if r["moteur"] == moteur}
        assert len(resultats) == 9
        empreintes = []
        for h in (192, 768, 3072):
            def ligne(nom):
                r = resultats[f"{nom} (192x{h})"]
                assert r["interactions"] == "cycle-eau" and float(r["p95 ms"]) >= 0
                assert int(r["tuiles totales"]) == 6 * (h // 32)
                assert int(r["mémoire résidente Kio"]) > 0  # cet essai graphique tourne sous Linux
                return r
            assert float(ligne("air-sec")["tuiles visitées/pas"]) == 0
            bassin = ligne("bassin-local")
            assert int(bassin["évaporation eau libre"]) > 0
            empreintes.append(bassin["empreinte climat du bassin 128x128"])
            pluie = ligne("pluie-etendue")
            assert int(pluie["pluie déposée"]) > 0
            assert float(pluie["tuiles visitées/pas"]) > 0.8 * int(pluie["tuiles totales"])
        assert len(set(empreintes)) == 1 and re.fullmatch(r"[a-f0-9]{8}", empreintes[0])
        assert float(bassin["tuiles visitées/pas"]) < int(bassin["tuiles totales"]) / 4
        relevé.update({(moteur, scene): (r["empreinte"], r["tuiles visitées/pas"]) for scene, r in resultats.items()})
    return relevé


def verifier(build):
    executable = build / "sandboxer"
    for scene in ("confluence", "besoin", "survol-sec", "paroi-froide", "averse"):
        options = [] if scene == "confluence" else ["--scene", scene]
        fumee = subprocess.check_output(
            [executable, "--smoke-test", "--taille", "320X180", "--fils", "1", *options],
            env=dict(os.environ, SDL_VIDEODRIVER="dummy"), text=True,
        )
        assert f"scène {scene}," in fumee, fumee

    banc = build / "sandboxer-banc"
    protocole = ["--largeur", "320", "--hauteur", "180", "--fils", "1", "--graine", "1",
                 "--echauffement", "100", "--mesures", "300"]
    attendus = couples_attendus(banc)
    cli = subprocess.check_output([banc, *protocole], text=True)
    assert len(attendus) == 48 and "48 lignes attendues, 0 manquantes" in cli
    verifier_reglages(cli)
    reference = empreintes(cli, attendus)
    assert empreintes(subprocess.check_output([banc, "--matrice", *protocole], text=True), attendus) == reference
    for moteur in CONFIGS.values():
        extrait = {cle: r for cle, r in reference.items() if r["moteur"] == moteur}
        rapport = subprocess.check_output([banc, "--moteurs", moteur, *protocole], text=True)
        assert empreintes(rapport, extrait.keys()) == extrait
    # Reproduire la traînée dans la scène réellement pilotée par la coquille.
    # Le témoin utilise la même atmosphère et le même terrain sans libellule.
    demos = subprocess.check_output(
        [banc, "--largeur", "160", "--hauteur", "90", "--fils", "1", "--echauffement", "0", "--mesures", "400",
         "--interactions", "cycle-eau", "--scenes", "survol-sec,survol-sec-temoin,paroi-froide,averse"], text=True)
    diagnostics = lignes(demos)
    assert len(diagnostics) == 24
    verifier_reglages(demos)
    for r in diagnostics:
        pluie, rosee = int(r["pluie déposée"]), int(r["rosée"])
        if r["scène"] == "survol-sec-temoin":
            assert pluie == rosee == int(r["condensation"]) == 0, r
        elif r["scène"] == "survol-sec" and "climat=zone" in r["réglages"]:
            assert pluie == int(r["condensation"]) == 0, r
        elif r["scène"] == "paroi-froide":
            assert rosee > 0, r
        elif r["scène"] == "averse":
            assert pluie > 0, r
    zones = [moteur for (climat, pose), moteur in CONFIGS.items() if climat != "pixel"]
    for w, h in ((320, 180), (640, 360), (960, 540), (1920, 1080)):
        survol = subprocess.check_output(
            [banc, "--largeur", str(w), "--hauteur", str(h), "--fils", "4", "--echauffement", "0", "--mesures", "400",
             "--moteurs", ",".join(zones), "--interactions", "cycle-eau",
             "--scenes", "survol-sec,survol-sec-temoin"], text=True)
        controle = lignes(survol)
        assert len(controle) == 2 * len(zones)
        for r in controle:
            assert int(r["condensation"]) == int(r["pluie déposée"]) == int(r["condensat fin"]) == 0, (w, h, r)
    with tempfile.TemporaryDirectory() as dossier:
        copie, climat = rapport_bouton(executable, Path(dossier))
    assert "48 lignes attendues, 0 manquantes" in copie
    assert reference == empreintes(copie, attendus), "Les empreintes du bouton et de la CLI diffèrent"
    cli_climat = subprocess.check_output([banc, "--echelle-cycle", "--fils", "1", "--echauffement", "100",
                                         "--mesures", "300"], text=True)
    assert echelle_cycle(climat) == echelle_cycle(cli_climat)
    # Au premier pas le contrôle d'équilibre lit toutes les tuiles. Sous la
    # pluie la passe physique les relit sans les compter deux fois.
    for chauffe, mesures in ((0, 1), (1, 1), (0, 2)):
        rapport = subprocess.check_output([banc, "--echelle-cycle", "--fils", "1",
                                           "--echauffement", str(chauffe), "--mesures", str(mesures)], text=True)
        for r in lignes(rapport):
            total = int(r["tuiles totales"])
            visites = float(r["tuiles visitées/pas"])
            if chauffe == 0 and mesures == 1:
                assert visites == total, r
            if r["scène"].startswith("air-sec "):
                assert visites == (0 if chauffe else total / mesures), r

    print(f"{len(attendus)} couples distincts et les mêmes empreintes dans le presse-papiers et la CLI")

    # Au format du relevé Android, la pluie et les pieds doivent agir pendant
    # la même fenêtre. Des contacts pendant l'échauffement ne suffisent pas.
    modes = ("empreintes+cycle-eau", "absorption+empreintes+cycle-eau")
    standard = subprocess.check_output(
        [banc, *protocole, "--largeur", "960", "--hauteur", "540", "--interactions", ",".join(modes)],
        text=True,
    )
    verifier_reglages(standard)
    paires = empreintes(standard, {couple for couple in attendus if couple[2] in modes})
    for ligne in paires.values():
        assert float(ligne["travail des appuis"]) != 0, ligne

    # Le tube en roche, sans sable, permet de distinguer un flux nul d’un bilan absent.
    repos = subprocess.check_output(
        [banc, "--scenes", "u-ferme", "--interactions", "absorption", *protocole,
         "--largeur", "96", "--hauteur", "54"], text=True
    )
    verifier_reglages(repos)
    for ligne_repos in lignes(repos):
        assert ligne_repos["eau retenue début"] == ligne_repos["eau retenue fin"]
        assert "Aucune variation de mouillage" in ligne_repos["remarque"], ligne_repos

    scenes = ["chute", "nuage", "confluence-temoin"]
    choix = subprocess.check_output([banc, "--moteurs", "principal", "--interactions", "temoin", "--scenes", ",".join(scenes), *protocole], text=True)
    assert [ligne["scène"] for ligne in lignes(choix)] == scenes

    # Les filtres à un seul réglage des builds 160 et 161 restent utilisables.
    anciens = subprocess.check_output(
        [banc, "--moteurs", "principal:poses=locales,principal:climat=zone8",
         "--interactions", "temoin", *protocole], text=True)
    assert [r["moteur"] for r in lignes(anciens)] == [CONFIGS["pixel", "locales"], CONFIGS["zone8", "reference"]]

    for options in (["--matrice", "--moteurs", "principal"], ["--matrice", "--scenes", ","]):
        essai = subprocess.run([banc, *options, *protocole], capture_output=True)
        assert essai.returncode == 2, options
    for moteur in ("inconnu", "cpp-pixels"):
        inconnu = subprocess.run([banc, "--moteurs", moteur, *protocole], capture_output=True, text=True)
        assert inconnu.returncode == 1
        erreurs = lignes(inconnu.stdout)
        assert {(r["scène"], r["interactions"]) for r in erreurs} == {(s, m) for _, s, m in attendus}
        assert all("CONFIGURATION INCONNUE" in r["remarque"] for r in erreurs), erreurs


if __name__ == "__main__":
    verifier(Path(sys.argv[1]).resolve())
