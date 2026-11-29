#!/usr/bin/env bash
# Hook UserPromptSubmit de Claude Code : ne s'exécute que dans la session principale,
# jamais dans les sous-agents. Synchronise la branche et demande une revue des
# changements reçus. Ne bloque jamais le message de l'utilisateur.

cd "${CLAUDE_PROJECT_DIR:-.}" 2>/dev/null || exit 0
git rev-parse --is-inside-work-tree >/dev/null 2>&1 || exit 0

branche=$(git rev-parse --abbrev-ref HEAD 2>/dev/null)
if ! git rev-parse --abbrev-ref '@{u}' >/dev/null 2>&1; then
  echo "Synchronisation Git : la branche « $branche » n'a pas de branche distante suivie, aucun pull n'a été fait. Signale-le à l'utilisateur avant de commencer la tâche."
  exit 0
fi

avant=$(git rev-parse HEAD)
if ! sortie=$(git pull --ff-only 2>&1); then
  echo "Synchronisation Git : \`git pull --ff-only\` a échoué sur « $branche » (commit courant ${avant:0:7}). Ne commence pas la tâche : signale l'échec à l'utilisateur."
  echo
  echo "$sortie" | tail -n 20
  exit 0
fi
apres=$(git rev-parse HEAD)

[ "$avant" = "$apres" ] && exit 0

cat <<MSG
Synchronisation Git : le pull a avancé « $branche » de ${avant:0:7} à ${apres:0:7}.

Règle obligatoire : avant de commencer ou de déléguer la tâche demandée, délègue l'examen de ces changements au sous-agent \`reviewer\`. Transmets-lui les commits $avant (avant) et $apres (après) ainsi que le contexte de la tâche, puis attends son résumé. Les sous-agents que tu lances ensuite partent de cette révision et ne refont ni le pull ni la revue.

Commits reçus :
$(git log --oneline "$avant..$apres")

Fichiers modifiés :
$(git diff --stat "$avant" "$apres" | tail -n 30)
MSG
exit 0
