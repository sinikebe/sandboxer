"""Vérifie les interactions affichées et simulées par la coquille sous X11."""
import hashlib
import subprocess
import time


def verifier_interactions(fenetre):
    def commande(*arguments):
        subprocess.run(["xdotool", *map(str, arguments)], check=True, timeout=15)

    def cliquer(x, y):
        commande("mousemove", "--window", fenetre, x, y, "click", 1,
                 "mousemove", "--window", fenetre, 5, 5)

    def capture(geometrie):
        return subprocess.check_output(
            ["import", "-silent", "-window", fenetre, "-crop", geometrie, "-depth", "8", "rgb:-"],
            timeout=10,
        )

    def attendre_boutons(position, premier_actif, second_actif):
        x1, x2, y = position
        actifs = bytes.fromhex("34 46 44")
        inactifs = bytes.fromhex("24 31 2f")
        attendus = (actifs if premier_actif else inactifs, actifs if second_actif else inactifs)
        fin = time.monotonic() + 10
        while time.monotonic() < fin:
            ligne = capture(f"{x2 - x1 + 1}x1+{x1}+{y}")
            if (ligne[:3], ligne[-3:]) == attendus:
                return
            time.sleep(0.05)
        raise AssertionError(f"État des boutons en {position} différent de {premier_actif}, {second_actif}")

    # Deux pixels de fond dans chaque paire de boutons de la fenêtre 1280 × 760.
    interactions = (14, 255, 46)
    pinceaux = (320, 425, 10)
    commande("windowfocus", fenetre)
    attendre_boutons(interactions, False, False)
    commande("key", "n")  # la simulation reste en pause, quel que soit le pas de démarrage
    cliquer(30, 128)  # Confluence, sous la rangée des réglages

    def simuler():
        # Le changement de pinceau visible confirme que la coquille a traité
        # tous les événements de pas avant de photographier la seule scène.
        commande("key", "1")
        attendre_boutons(pinceaux, True, False)
        commande("key", "--repeat", 180, "--delay", 8, "n")
        commande("key", "2")
        attendre_boutons(pinceaux, False, True)
        return hashlib.sha256(capture("1100x435+90+260")).digest()

    temoin = simuler()
    commande("key", "a")
    attendre_boutons(interactions, True, False)
    absorption = simuler()
    cliquer(270, 56)
    attendre_boutons(interactions, True, True)
    les_deux = simuler()
    cliquer(30, 56)
    attendre_boutons(interactions, False, True)
    empreintes = simuler()
    assert len({temoin, absorption, empreintes, les_deux}) == 4, "Deux modes rendent la même scène à 180 pas"
    commande("key", "e")
    attendre_boutons(interactions, False, False)
    assert simuler() == temoin, "Le retour au témoin doit reproduire la même scène à 180 pas"

    # Le bouton du cycle et son raccourci changent aussi le monde qui est rendu.
    cliquer(515, 56)
    cycle = simuler()
    assert cycle != temoin, "Le cycle doit modifier la scène"
    # Le réglage à froid recharge Confluence à la même graine. Les trois
    # images sont distinctes et un tour complet retrouve la référence.
    cliquer(55, 94)
    zone8 = simuler()
    cliquer(55, 94)
    zone16 = simuler()
    # Le second bouton change le calcul de la pose tout en conservant
    # la grille et le climat sélectionné au terme des mêmes 180 pas.
    def libelle_poses():
        return capture("170x24+272+82")

    reference = libelle_poses()
    cliquer(305, 94)
    assert simuler() == zone16 and libelle_poses() != reference, "Poses locales en zone 16"
    cliquer(305, 94)
    assert simuler() == zone16 and libelle_poses() == reference, "Retour aux poses de référence"
    assert len({cycle, zone8, zone16}) == 3, "Le sélecteur de climat ne change pas la physique rendue"
    cliquer(55, 94)
    assert simuler() == cycle, "Le retour au climat au pixel ne reproduit pas le témoin"
    commande("key", "c")
    assert simuler() == temoin, "Couper le cycle doit rétablir le témoin"
    commande("key", "a")
    cliquer(960, 128)  # retour à l'affichage Personnages pour l'essai du bouton Mesurer
    attendre_boutons(interactions, True, False)
    for _ in range(4):  # recharger aux quatre tailles, puis retrouver 320 × 180
        cliquer(555, 22)
        attendre_boutons(interactions, True, False)
    commande("windowsize", "--sync", fenetre, 480, 340)
    compacts = (14, 147, 65)
    attendre_boutons(compacts, True, False)
    cliquer(162, 73)
    attendre_boutons(compacts, True, True)
    cliquer(30, 73)
    attendre_boutons(compacts, False, True)
    cycle_compact = (14, 283, 65)
    attendre_boutons(cycle_compact, False, False)
    cliquer(298, 73)
    attendre_boutons(cycle_compact, False, True)
    commande("key", "c")
    attendre_boutons(cycle_compact, False, False)
    commande("windowsize", "--sync", fenetre, 1280, 760)
    attendre_boutons(interactions, False, True)
