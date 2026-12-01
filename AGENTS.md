# Travailler sur Sandboxer

Plusieurs personnes et agents peuvent travailler en parallèle. Avant de modifier ou de publier des fichiers, vérifie l’état de ta copie locale et les changements sur la branche distante. Préserve les modifications des autres contributeurs et signale les chevauchements.

Les rôles des agents sont définis dans `agents/`, à raison d’un fichier Markdown par rôle. Chaque outil référence la fiche commune depuis sa propre configuration. Quand le comportement d’un rôle évolue, mets à jour sa fiche commune.

- [Ingénieur performance](agents/ingenieur-performance.md)
- [Reviewer](agents/reviewer.md)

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
