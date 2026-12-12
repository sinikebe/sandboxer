# Travailler sur Sandboxer

Plusieurs personnes et agents peuvent travailler en parallèle. Avant de modifier ou de publier des fichiers, vérifie l’état de ta copie locale et les changements sur la branche distante. Préserve les modifications des autres contributeurs et signale les chevauchements.

Les rôles des agents sont définis dans `agents/`, à raison d’un fichier Markdown par rôle. Chaque outil référence la fiche commune depuis sa propre configuration. Quand le comportement d’un rôle évolue, mets à jour sa fiche commune.

- [Ingénieur performance](agents/ingenieur-performance.md)
- [Reviewer](agents/reviewer.md)
- [Arbitre](agents/arbitre.md)

## Moteur actif et mesures

Développe les nouvelles interactions dans `principal`. La branche `archive`, au commit `cd17a55` du build 150, conserve les douze moteurs et leur banc historique. Le développement des onze autres moteurs est en pause. Le suivi de cette décision est dans #68.

Le moteur multi-échelle (`engines/multiscale/`, conception dans #79) est un chantier à part, demandé par Rodrigue pour les grandes cartes. Il a ses propres essais. Dans l’application, le bouton MOTEUR le propose à côté du principal ; le banc ne le mesure que s’il est affiché ou nommé avec `--moteurs`.

Dans l’application et le banc, compare le moteur principal à lui-même. Mesure un témoin avec toutes les fonctionnalités coupées et chaque combinaison de fonctionnalités actives sur Confluence. Utilise le même build, la même scène, la même graine, les mêmes dimensions et le même protocole pour toutes les lignes. Pour un essai sur appareil, observe d’abord l’effet en scène, puis consigne le relevé dans #42 selon le protocole de #23.

## Revue adversariale des modifications

L’agent qui pilote la tâche réunit ses modifications et celles des auteurs délégués. Toute modification du dépôt, y compris de configuration ou de documentation, est relue avant livraison et chaque constat est arbitré. Sur les branches où un push publie un build, ces étapes précèdent le premier push qui contient la modification ou sa correction.

1. Confie le diff complet et l’objectif du changement à un reviewer distinct des auteurs. Il cherche les défauts susceptibles de bloquer la livraison ou l’usage prévu.
2. Transmets tous ses constats et le même diff (patch ou paire de révisions) à un arbitre distinct des auteurs et du reviewer. Pour chaque constat, l’arbitre vérifie les faits et motive sa décision de **corriger**, d’**ignorer** ou de **remonter à l’utilisateur**.
3. Consigne chaque constat, sa décision et sa justification, y compris pour les constats ignorés. Si le changement est lié à une pull request, utilise sa relecture et reprends le fil existant s’il y en a un. Si la pull request est prévue, conserve ces éléments et publie-les dès son ouverture, même si le constat a déjà été traité. Pour un travail hors pull request, cherche l’issue qui traite du sujet et complète-la, ou crée-la. Garde une référence au diff examiné pour chaque tour de revue.
4. Pour **corriger**, applique la correction, fais relire le diff obtenu et consigne le résultat de la vérification. Tout constat nouveau ou persistant repasse par l’arbitre et reçoit une décision consignée. Pour **remonter à l’utilisateur**, pose-lui la question et suspends la livraison de la partie qui dépend de sa réponse. Reporte sa réponse et la suite donnée au même endroit.

## Branches

- `main` est la branche par défaut : elle porte la version publiée.
- `dev` porte le code juste avant `main`.
- Chaque fonctionnalité se développe sur sa propre branche, qui part de `dev` et y revient par une pull request, fusionnée sans squash.
- Une branche est supprimée automatiquement quand sa pull request est fusionnée. Une règle du dépôt empêche de supprimer `main` et `dev` ou d’y pousser en force.
- `conception` est l’ancienne branche de travail ; elle sera supprimée.

## Conception et problèmes : les issues GitHub

Les documents de conception et les problèmes se rédigent dans des issues GitHub du dépôt, et non plus dans des fichiers Markdown de `conception/`. Une issue par sujet, avec son contexte, les choix faits et une liste de points à vérifier. Les anciens fichiers de `conception/` ont été migrés dans les issues #19 à #28 (besoin : #19, choix techniques : #20) ; les nouvelles décisions et remarques vont dans les issues.

Les issues se ferment quand le code arrive dans `main`. Une pull request vers `dev` cite chaque issue qu’elle corrige entièrement avec un mot-clé de fermeture dans sa description (« Closes #12 ») ; sinon écrire « Refs #12 » et dire ce qui reste. La pull request de `dev` vers `main` reprend les lignes « Closes » de toutes les pull requests qu’elle apporte : c’est à cette fusion que GitHub ferme les issues.

## Notes de mise à jour dans les messages de commit

Chaque commit porte une note de mise à jour dans son message, sous le titre et une ligne vide. Elle comprend deux rubriques en langage simple, écrites pour la personne qui teste l’application : « Ce qui change : » (ce qui est différent à l’écran ou dans le comportement) et « À quoi s’attendre : » (ce qu’il faut regarder ou essayer, et les limites connues). Pour un commit sans effet sur l’application, par exemple un document, écrire « Ce qui change : rien dans l’application » et résumer le changement en une phrase. L’application de test affiche ces notes dans son historique.

## Objets GitHub : labels, jalons, liens et modèles

Utilise les fonctions de GitHub adaptées à chaque objet pour le classer et le relier aux autres. Chaque issue et chaque pull request doit porter les labels et le jalon définis ci-dessous. Complète ce classement lorsque tu constates un oubli, même sur une contribution existante. Pour les releases et les tags, suis la section « Releases et tags ».

### Labels

La liste de référence est [`.github/labels.yml`](.github/labels.yml). Utilise ces labels et n’en invente pas à la volée : pour en ajouter ou en renommer un, modifie ce fichier et applique le même changement au dépôt dans la même pull request.

Chaque issue et chaque pull request porte :

- un seul `type/…` (bug, évolution, performance, conception, suivi, sécurité, documentation, maintenance) ;
- au moins une `zone/…` (moteurs, coquille, banc, publication, dépôt) ;
- une `priorité/…` pour un bug, et pour toute autre issue dont l’ordre de traitement compte ;
- une `plateforme/…` seulement si le sujet est propre à une plateforme ;
- `confirmé` quand le constat a été reproduit ou relu dans le code, `attente/décision` quand il faut une réponse de Rodrigue, `attente/appareil` quand il faut un essai sur un vrai appareil. Retire le label d’attente dès que l’attente est levée.

Une issue fermée sans correction reçoit `clos/doublon`, `clos/abandonné` ou `clos/invalide`, avec un commentaire qui dit pourquoi.

### Jalons

Chaque issue et chaque pull request est rattachée à un jalon (milestone), qui regroupe les travaux d’un même objectif et montre son avancement. Une pull request prend le jalon des issues qu’elle traite. Crée un jalon quand un nouvel objectif ne rentre dans aucun jalon ouvert, avec une description d’une phrase ; ferme-le quand toutes ses issues sont fermées.

### Assignation et relecture

- Une pull request est assignée à `sinikebe`, qui la relit. GitHub refuse de demander une relecture à l’auteur d’une pull request, et celles des agents sont créées sous son compte : l’assignation en tient lieu.
- Une issue est assignée à `sinikebe` quand elle attend une action de sa part (`attente/décision`, `attente/appareil`). L’assignation est retirée avec le label d’attente.

### Relectures plutôt que commentaires

Pour donner un avis sur une pull request, utilise une relecture GitHub (review) et non un simple commentaire :

- les remarques qui portent sur une ligne se placent sur cette ligne, avec une suggestion de code quand la correction tient en quelques lignes ;
- la relecture se termine par un verdict : approbation, demande de changements, ou « commentaire » avec la conclusion écrite dans son texte ;
- on répond à une remarque dans son fil. Résous-le après avoir vérifié et poussé la correction, ou justifié la décision de l’ignorer. Garde un fil remonté à l’utilisateur ouvert jusqu’à sa réponse et au traitement qu’elle entraîne.

Quand la relecture n’est pas possible, reviens au simple commentaire. C’est le cas quand GitHub refuse le verdict (il n’accepte ni approbation ni demande de changements de la part de l’auteur de la pull request, et les agents écrivent sous le compte de `sinikebe` : essaie alors la relecture de type « commentaire », qui garde les remarques sur les lignes), quand la remarque ne porte sur aucune ligne du diff (par exemple un échec de l’intégration continue), et sur une issue, qui n’a pas de relecture.

### Liens entre issues et pull requests

- Les mots-clés « Closes #n » et « Refs #n » suivent la règle de la section « Conception et problèmes ». Le titre de la pull request rappelle l’issue principale. Ne ferme pas une issue à la main parce que sa correction est dans `dev`.
- Une issue de suivi (`type/suivi`) liste ses issues dans une liste de cases à cocher « - [ ] #n », pour que GitHub affiche l’avancement.
- Cite les issues, pull requests et commits par leur numéro ou leur identifiant (#n, SHA) plutôt que par une description, pour que GitHub crée les renvois.

### Modèles

Les modèles d’issue sont dans [`.github/ISSUE_TEMPLATE/`](.github/ISSUE_TEMPLATE) (bug, évolution, conception, suivi) et celui des pull requests dans [`.github/PULL_REQUEST_TEMPLATE.md`](.github/PULL_REQUEST_TEMPLATE.md). Un objet créé par l’API ne passe pas par ces modèles : reprends leurs rubriques et leurs labels à la main.

### Releases et tags

Les releases et leurs tags sont créés par l’intégration continue, un par build, sous la forme `branche/<identifiant>/build-<numéro>` ; seules celles de `main` ne sont pas des préversions. Ne crée ni tag ni release à la main. Si un autre type de tag devient nécessaire (par exemple une version publique `v1.0`), décris d’abord sa forme ici.

### Tableaux de projet

Pas de tableau de projet (GitHub Projects) pour l’instant : les labels, les jalons et les issues de suivi suffisent à la taille actuelle. Quand un tableau sera utile, il sera décrit ici.
