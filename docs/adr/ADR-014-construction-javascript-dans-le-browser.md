# ADR-014 : Construire les ressources web dans le moteur du navigateur

## Versions

| Version | Date | État | Auteur | Évolution | Commit |
| --- | --- | --- | --- | --- | --- |
| 0.1 | 2026-10-20 | Proposée | Ambroise Leclerc | Proposition et première implémentation du résolveur npm et du compilateur navigateur. | À renseigner après intégration. |
| 0.2 | 2026-10-22 | Proposée | Ambroise Leclerc | Alignement sur ADR-016 : la proposition devient la base de l'architecture ; preuves multiplateformes manquantes listées. | [404fed2](https://github.com/ambroise-leclerc/WebFront/commit/404fed2c2145d4faba8efee035e10522ff87a91f) |
| 1.0 | 2026-10-24 | Acceptée | Ambroise Leclerc | Qualification multiplateforme du parcours développeur (#316) : la proposition est acceptée. | [#348](https://github.com/ambroise-leclerc/WebFront/pull/348) |
| 1.1 | 2026-12-05 | Proposée | Ambroise Leclerc | `wf dev` remplace la feuille de style seule sans recharger la page (#763). | [e1bc438](https://github.com/ambroise-leclerc/WebFront/commit/e1bc4381) |
| 1.2 | 2026-12-06 | Proposée | Ambroise Leclerc | Remplacement à chaud des modules en développement : graphe de modules, canal de mise à jour, React Fast Refresh, `import.meta.hot` et limites (#763). | Branche `763-hmr` |
| 1.3 | 2026-12-06 | Proposée | Ambroise Leclerc | Un `import()` littéral est lié par le registre de l'aperçu à chaud comme un import statique ; un spécificateur calculé reste au navigateur (#763, environnement 1.3.3). | Branche `763-hot-dynamic-imports` |

## Statut et date

**Acceptée le 2026-10-24** (proposée le 2026-10-20). Preuves (#316) : le parcours `Journey*` (create, init, install, check, test, build, embed, compilation et exécution de l'application embarquée depuis un répertoire vide, permission refusée, cache hors ligne puis restauré) est vert sous CEF (GCC et Clang, réseau public coupé), WebKitGTK, WKWebView et WebView2 ([exécution de la PR](https://github.com/ambroise-leclerc/WebFront/actions/runs/40081726319) et [dispatch](https://github.com/ambroise-leclerc/WebFront/actions/runs/40081723204)) ; un échantillon de treize paquets npm réels (React, TypeScript, `@types/*`, jasmine-core…) est installé depuis le registre local ; la release 0.6.0 est publiée et vérifiée.

## Contexte

Le gestionnaire d'outils de l'ADR-010 installe des outils déjà assemblés, sans dépendances. Le nouveau
parcours doit aussi installer des bibliothèques npm ordinaires et construire un TSX local sans Node.
Il ne s'agit pas de fournir toutes les API Node.js ou toutes les commandes npm dans un navigateur.

## Décision proposée

Séparer l'installation des bibliothèques applicatives du store des outils existants. Télécharger
métadonnées et archives avec le navigateur, vérifier SHA-512, refuser scripts d'installation et
extensions natives, résoudre les plages semver et garder les arêtes du graphe ainsi que plusieurs
versions d'un même paquet. Les peers requis doivent être satisfaits par des racines explicites ou
dépendances directes compatibles ; un conflit est une erreur. Les dépendances optionnelles ne sont
pas installées dans cette première version.

`webfront-packages.lock.json` enregistre racines, versions exactes, intégrités et graphe. Les sources
sont conservées dans un cache par nom/version/intégrité. L'écriture du lock constitue le point de
publication de l'installation ; un échec peut laisser du cache inutilisé, sans changer le lock.

Un Worker exécute esbuild/WASM pour les entrées JS/TS/JSX/TSX, CSS et ressources. Un filesystem
virtuel résout les imports du projet et des paquets, leurs exports navigateur et modules CommonJS.
Les lectures du projet transitent par les callbacks C++ bornés existants. Les imports réseau, API
Node absentes et exports privés échouent explicitement. Les bibliothèques ne sont pas exécutées
pour découvrir leurs exports ou lancer leurs scripts d'installation.

`wf preview` publie les résultats puis les affiche dans la même fenêtre. L'aperçu utilise le bridge
ordinaire, y compris les erreurs et les Promises. Ctrl+C termine un build navigateur ; aucun
processus C++ de compilation ou shell n'est lancé. La transformation TS n'effectue pas de typecheck.

## Alignement sur l'ADR-016

[ADR-016](ADR-016-bootstrap-comme-socle.md) retient cette proposition comme base de l'architecture.
Elle est **Acceptée** depuis les preuves de #316 (voir le statut). Les providers et composants historiques évoqués ici suivent la
trajectoire de retrait de l'ADR-016.

## Remplacement à chaud des modules (1.1 et 1.2, développement seulement)

`wf dev`, et lui seul, met à jour l'aperçu sans le recharger, pour que le document, le pont et son `UI` demeurent.

- **Feuille de style.** Si seul `app.css` change, la nouvelle feuille est chargée dans le document.
- **Aperçus concernés.** Ceux qui incluent `react-dom` ou utilisent `import.meta.hot`. Les autres restent le bundle
  ordinaire, rechargé à chaque changement.
- **Graphe.** Le build esbuild ordinaire reste exécuté d'abord : il donne les diagnostics, le CSS, les ressources et,
  par son `metafile`, le graphe résolu. Chaque module du projet est ensuite transformé seul en une fabrique CommonJS
  d'un registre, retransformé uniquement quand sa source change ; les paquets importés forment un seul script, reconstruit
  quand leurs entrées ou le lock changent. Aucune seconde résolution d'imports n'est écrite.
- **Canal.** Le même `app.js` publié contient le registre et tous les modules ; une publication y joint `update.js`
  avec les seuls modules modifiés, que la boucle charge comme script dans le document affiché (même origine, sans
  `eval`). Aucune connexion ni fonction C++ nouvelle.
- **Frontières.** Un module accepte par `import.meta.hot.accept()` (lui-même seulement ; `dispose`, `data`,
  `invalidate`) ou parce que tous ses exports sont des composants React. Sinon la mise à jour remonte vers ses
  importateurs ; sans frontière, ou en cas d'échec, la page est rechargée et la raison écrite.
- **React Fast Refresh.** `react-refresh` et la transformation Babel (`@babel/standalone`) sont verrouillés dans le
  lock de l'environnement, servis par lui, la transformation n'étant téléchargée que pour un projet React.
  `build`, `preview`, `test` et `embed` ne les incluent pas et définissent `import.meta.hot` comme `undefined`.
- **Imports dynamiques.** Un `import()` littéral est une dépendance du registre comme un import statique : il devient
  `__wfImport(...)`, qui charge le module par le registre, et le module chargé se remplace comme les autres
  (environnement 1.3.3). Un `import()` d'un spécificateur calculé reste au navigateur, comme dans le bundle.
- **Limites.** Aperçu en mode développement, modules du projet non minifiés ; pas d'`await` de premier niveau
  (bundle ordinaire dans ce cas) ; pas d'`accept` des dépendances ni de liaisons
  ES vivantes vers les anciens importateurs. Ce n'est pas la sémantique d'un build : `wf preview` reste la référence.
- **Alternatives écartées.** Une transformation Refresh écrite à la main ou par expressions régulières (signatures des
  hooks incertaines) ; un serveur de modules ES natifs (une requête par module et une seconde résolution des paquets) ;
  Babel pour tous les projets (poids sans utilité).

## Alternatives et conséquences

- Un service distant de bundling introduirait une dépendance de construction externe et un autre
  contrat de confiance ; les sources sont ici construites localement.
- Des polyfills Node généraux ou l'émulation de scripts npm étendraient fortement le contrat ; ils
  restent hors périmètre. Les paquets doivent être utilisables dans un navigateur.
- Le compilateur WASM est téléchargé à la demande ; son poids n'affecte pas le binaire initial.
- Une nouvelle installation peut recalculer des plages transitives ; le diff du lock doit être
  revu. Preview/embed réutilisent exactement le graphe local déjà verrouillé. Une commande de
  restauration du cache depuis le lock sur une nouvelle machine reste à concevoir.

## Règles et vérification

Ne pas aplatir toutes les versions sous un nom unique. Préserver l'installation existante après
échec ou annulation. Borner téléchargements, décompression, nombre de paquets et temps de build.
Tester transitivité, cycles, versions multiples, peers, intégrité, exports conditionnels et imports
non disponibles. La preuve navigateur doit utiliser le vrai compilateur WASM et un registre local.

## Références

- [Environnement développeur](../DEVELOPER_ENVIRONMENT.md), [ADR-013](ADR-013-bootstrap-developpeur-a-la-demande.md),
  [ADR-003](ADR-003-protocole-binaire-et-bornes.md), [ADR-010](ADR-010-composants-et-outils-optionnels.md).
