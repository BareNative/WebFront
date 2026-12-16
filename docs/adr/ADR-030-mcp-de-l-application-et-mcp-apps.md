# ADR-030 : Un MCP de l'application, distinct de l'automatisation développeur, et ses vues MCP Apps

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-08 | Proposée | Ambroise Leclerc | Issue #833. Décision initiale : WebFront sert, à la demande de l'application et en distribution aussi, un MCP qui expose ses propres fonctions (« MCP de l'application »), distinct de l'automatisation de l'ADR-019/025 ; une fonction se déclare une fois pour trois publics (la page, le modèle, une vue MCP Apps) ; ses arguments sont une structure décrite ; les vues sont des ressources `ui://` produites à la construction ; `WebFront.js` gagne un transport `postMessage` pour elles ; la provenance d'un appel n'est garantie que par la visibilité de l'outil ; le MCP distant reste hors périmètre. | Branche `833-application-mcp` |
| 1.1 | 2026-12-08 | Proposée | Ambroise Leclerc | Première recette sur la fenêtre et un hôte MCP Apps. Admission par canal, valeurs JavaScript, durée de vie des appels et migration de SiliconForge. | PR #834. |
| 1.2 | 2026-12-09 | Proposée | Ambroise Leclerc | Implémentation de la vue (#845). La table de conversion est écrite dans le document par le service, depuis son catalogue, et non à la construction ; l'adaptateur est un script JavaScript lisible, que CMake place dans la vue sans `wf`. | Branche `845-mcp-view-adapter` |
| 1.3 | 2026-12-10 | Acceptée | Ambroise Leclerc | Issue #875 : acceptation après le premier jalon produit. Essais datés dans [PROJECT_STATUS](../PROJECT_STATUS.md) et écarts de l'implémentation consignés ci-dessous. L'API publique des vues est figée : elle ne change que par un amendement de cet ADR. | #875 |
| 1.4 | 2026-12-10 | Acceptée | Ambroise Leclerc | Le transport partagé admet `Sec-Fetch-Mode: cors` ([ADR-025](ADR-025-mcp-http-dans-l-application.md), amendement 1.7) : VS Code se connecte sans relais. L'API des vues ne change pas. | #873 |
| 1.5 | 2026-12-11 | Acceptée | Ambroise Leclerc | Issue #890 : un outil `.model` peut fournir ses schémas et échanger du texte JSON (section 3). L'API des vues ne change pas. | #890 |
| 1.6 | 2026-12-11 | Acceptée | Ambroise Leclerc | Issue #891 : l'application peut observer l'ouverture d'une session (section 8). | #891 |
| 1.7 | 2026-12-11 | Acceptée | Ambroise Leclerc | Issue #892 : l'application peut fournir le jeton (section 4). | #892 |
| 1.8 | 2026-12-16 | Acceptée | Ambroise Leclerc | Issue #946 (ADR-032) : le contrat de valeurs admet le dictionnaire à clés textuelles et la variante (section 3). Le codage binaire du pont ne change pas. | Branche `946-values-dictionaries-variants` |

## État et portée

**Acceptée le 2026-12-10** (#875), après le premier jalon produit (migration, étape 2). WebFront permet déjà à un agent de
construire et de tester une UI avec `wf` ; cette décision porte sur le produit livré. L'objectif est qu'un auteur puisse
présenter une opération C++ dans sa fenêtre, fournir au modèle un résultat qu'il peut expliquer et donner à la personne une
vue interactive dans la conversation. La prise en charge d'un hôte n'est annoncée qu'après son essai.

Les essais sont la matrice des hôtes de [PROJECT_STATUS](../PROJECT_STATUS.md) : la recette automatisée `McpReferenceHost`
sur l'hôte de référence du SDK, et Goose desktop 1.62.0 sous Linux (2026-12-09), premier hôte de bureau accepté. Elles
n'engagent que les configurations essayées. L'API publique des vues, listée dans
[APPLICATION_MCP](../APPLICATION_MCP.md#the-frozen-api-of-the-views), est figée : tout changement passe par un amendement.

**Écarts constatés pendant l'implémentation**, par rapport au texte des versions 1.0 et 1.1 :

- la table de conversion d'une vue est écrite par le service à l'ouverture, depuis son catalogue, et non à la construction
  (version 1.2) ;
- le premier hôte de bureau accepté est Goose, pas VS Code avec GitHub Copilot. Essayé le 2026-12-10, VS Code 1.150.0 affiche
  la vue et son bouton fonctionne, à travers un relais : il envoie `Sec-Fetch-Mode`, que l'écouteur refusait alors
  (admis depuis la version 1.4, et VS Code a alors fonctionné sans relais) ;
- l'essai de Goose passait par un relais local qui ajoutait le jeton ;
- l'hôte de référence du SDK ne déclare pas l'extension : il reçoit le catalogue textuel (section 5). La recette ajoute la
  déclaration à son client, et un relais ajoute le jeton, une page web n'atteignant pas l'écouteur (section 9) ;
- ChatGPT Desktop 26.1201.41126 déclare l'extension et lit la vue sans l'afficher, son déploiement progressif en
  décidant ; Vibe Desktop 1.8.0 ne déclare pas l'extension ;
- la migration du premier consommateur (étape 3) reste à constater.

L'ADR amende le point 8 de l'[ADR-025](ADR-025-mcp-http-dans-l-application.md) pour le seul MCP applicatif.
L'automatisation développeur reste régie par les ADR-019, 025 et 026. Le pont de la fenêtre garde le codec de
l'[ADR-003](ADR-003-protocole-binaire-et-bornes.md) et les contrôles de l'[ADR-008](ADR-008-contenu-de-confiance-et-origines.md).

## Contexte

### Deux usages de MCP

WebFront sert déjà un MCP : celui de l'**automatisation développeur**. Un agent y pilote la fenêtre de développement pour
construire l'application (check, build, test, preview, inspect), sous des grants que fixe le propriétaire natif, dans une
session dont le jeton meurt avec elle. L'ADR-025 l'a placé sur un écouteur loopback distinct de la page, avec un jeton de
256 bits et des refus stricts de `Host`, `Origin`, `Sec-Fetch-*` et `Content-Type` ; il ne compile pas en distribution.

Un autre usage apparaît chez les applications construites sur WebFront : le **MCP de l'application**, par lequel
l'application expose son propre domaine à un agent, dans le produit livré. SiliconForge en est le premier cas : son agent
charge un firmware, appuie sur un bouton du breadboard, mesure une broche et lance un essai du banc, et la personne voit
chaque action dans la fenêtre (SiliconForge, ADR 0011, 2026-11-19). Faute de ce service dans WebFront, SiliconForge a écrit
son propre serveur (`apps/siliconforge/Mcp.hpp`, environ 400 lignes) au-dessus de `webfront::http`. Ce serveur :

- est une route `/mcp/` du serveur qui sert la page, l'option que l'ADR-025 a écartée deux jours plus tard ;
- parle la révision 2025-06-18 du protocole, quand l'automatisation parle la 2025-11-25 ;
- tire un jeton de 128 bits, admet un en-tête `Origin` de boucle locale, et passe le jeton aux clients par l'environnement
  du terminal de l'application, voie que l'ADR-025 a écartée pour l'automatisation ;
- tient sa table d'outils à côté des `cppFunction` qu'utilise sa page, pour les mêmes opérations.

Chaque application qui suivrait cet exemple réécrirait et ferait auditer les mêmes contrôles, et divergerait.

### MCP Apps

L'extension MCP Apps (identifiant `io.modelcontextprotocol/ui`, spécification stable du 2026-01-26) permet à un outil de
désigner une ressource `ui://` : une page HTML (`text/html;profile=mcp-app`) que l'hôte affiche dans un iframe isolé de la
conversation. La vue parle à l'hôte en JSON-RPC sur `postMessage` (`ui/initialize`, `ui/message`,
`ui/update-model-context`, `ui/request-display-mode`, `ui/open-link`), et appelle les outils du serveur par `tools/call`,
que l'hôte relaie. Chaque outil déclare sa visibilité (`_meta.ui.visibility`, `"model"`, `"app"` ou les deux, par
défaut les deux) : l'hôte ne présente pas au modèle un outil sans `"model"`, et refuse à la vue un outil sans `"app"`.
Les modes d'affichage sont `inline`, `fullscreen` et `pip` ; l'hôte décide. Le serveur devrait vérifier que le client
déclare l'extension avant d'annoncer des outils à interface, et un outil rend toujours un `content` textuel utile.

Ce modèle reprend presque mot pour mot celui du pont : une page qui appelle des fonctions C++ nommées. Les hôtes cités par le projet MCP Apps
comprennent Claude, Claude Desktop, VS Code (GitHub Copilot), Microsoft 365 Copilot, Goose, Postman et MCPJam.
Le SDK officiel est en TypeScript.

### Ce que WebFront a déjà

- L'écouteur MCP loopback de l'ADR-025 (`automation/McpHttp.hpp`) : admission bornée, jeton, refus, sessions MCP,
  `MCP-Protocol-Version`.
- Les structures décrites (`webfront::bridge::Struct<T>`, [BRIDGE_TYPES](../BRIDGE_TYPES.md)) : noms de champs, ordre,
  bornes numériques, structures imbriquées ; d'une ligne avec la réflexion de C++26. Elles produisent déjà la déclaration
  TypeScript de la page.
- Les exigences d'appelant à l'enregistrement (`callers::Requirement`, ADR-008 version 1.4), évaluées avant l'appel.
- `webfront_embed_directory`, qui embarque une interface dans l'exécutable, et le HTML compilé que l'ADR-008 (1.4) dote
  d'une `Content-Security-Policy` par défaut.
- Le projet d'interface de transport sous `WebLink` et dans `WebFront.js` ([ADR-017](ADR-017-acces-direct-aux-frontends.md)),
  dont le WebSocket est une implémentation.

## Possibilités comparées

| Voie | Intérêt | Limites | Position |
| --- | --- | --- | --- |
| Statu quo : chaque application écrit son MCP | Aucun travail dans WebFront. | Contrôles réécrits et audités par application ; versions qui divergent ; table d'outils doublée ; pas de vues sans réécrire le SDK. | Écartée. |
| Un grant de plus dans l'automatisation (ADR-025) | Un seul serveur, un seul jeton. | L'automatisation ne compile pas en distribution et vit le temps d'une session de développement ; ses grants donnent l'autorité de l'environnement développeur, pas celle d'un produit. | Écartée. |
| Route `/mcp` sur le serveur de la page (SiliconForge, ADR 0011) | Un seul port. | Écartée par l'ADR-025 (même origine que la page, contrôles du pont et du MCP sur un port, exposition avec le TLS de l'application). | Écartée. |
| Processus Node avec le SDK officiel à côté de l'application | Le SDK de référence. | Second exécutable et runtime, que l'ADR-025 vient de retirer ; contraire au cœur C++ sans runtime hôte (ADR-001). | Écartée. |
| La vue ouvre le pont WebSocket vers l'application (`connectDomains` vers 127.0.0.1) | Le pont entier dans la vue, flux compris. | L'ADR-008 (1.4) refuse un pont ouvert depuis un cadre ; un hôte web n'atteint pas la boucle locale de l'utilisateur ; contourne le relais et le consentement de l'hôte. | Écartée. |
| **Un MCP de l'application dans WebFront, sur un écouteur dédié qui reprend le transport de l'ADR-025, avec des vues MCP Apps** | Un enregistrement commun quand les contrats coïncident, des contrôles audités une fois, un seul exécutable, distribution possible. | Un service réseau dans le produit livré ; une partie du pont seulement traverse MCP (section 3). | **Retenue.** |

## Décision

### 1. Deux MCP, deux autorités

L'application qui le demande sert un **MCP de l'application** :

```cpp
#include <webfront/mcp/Application.hpp>

auto mcp = webfront::mcp::serve(app, {.name = "siliconforge", .instructions = text});
```

- Il est distinct de l'automatisation : autre écouteur, autre jeton, autres sessions MCP, autre catalogue. Les deux
  peuvent tourner ensemble pendant le développement ; aucun outil de l'un n'apparaît dans l'autre.
- Il **compile en distribution** : c'est une fonction du produit. La garde de l'ADR-025 (point 8) reste entière pour
  l'automatisation et ne s'étend pas à cet en-tête.
- L'objet rendu par `serve` détient le service. Sa destruction ou l'arrêt de l'application ferme l'écouteur,
  révoque le jeton et retire le fichier de configuration (sections 4 et 7).
- Sans appel à `serve`, rien n'est écouté ; avec lui, seules les fonctions exposées explicitement (section 2) sont des
  outils. Une fonction enregistrée pour la page seule ne l'est jamais.

### 2. Enregistrement et admission par canal

Quand le nom, les arguments et le résultat conviennent aux deux interfaces, l'auteur enregistre une fois sa fonction.

```cpp
app.cppFunction("measure", measure, webfront::callers::localView,
                webfront::mcp::expose{.model = true, .app = true, .readOnly = true,
                                      .view = "measure", .description = "Measure a signal on a pin"});
```

Le pont applique sa `callers::Requirement` entière, y compris `when` et les prédicats composés.
Le MCP applique sa propre admission (authentification, catalogue de la session, écritures permises).
Il n'interprète ni le libellé ni le prédicat du pont. Dans l'exemple, un navigateur ordinaire est refusé,
la vue native prouvée peut mesurer et un client MCP authentifié peut appeler l'outil selon le catalogue négocié.

Quand les interfaces diffèrent, l'auteur enregistre deux adaptateurs qui appellent la même opération métier.
Un enregistrement sur le seul catalogue MCP accepte son propre nom, sa description et, si nécessaire, un premier
paramètre injecté `const mcp::Call&` (session, nom de client déclaré, visibilité de l'outil). Le pont garde ses
adaptateurs prenant `UI`. Une déclaration commune accepte seulement les arguments métier ; le compilateur refuse
les deux formes de contexte injecté sur cette déclaration. Les enregistrements (pont complet ou façade légère de l'[ADR-029](ADR-029-en-tete-leger-du-bridge.md)) gardent leurs garanties documentées.
Le catalogue est construit avant l'ouverture du service.
Chaque outil exige un nom unique, une description et au moins un public. Les préfixes réservés restent protégés.
`.model` et `.app` produisent la liste explicite `_meta.ui.visibility` pour les sessions compatibles.

### 3. Contrat de valeurs de la première version

L'entrée est un objet vide ou une structure décrite par `bridge::Struct<T>`. Les descripteurs C++ donnent le nom,
l'ordre, le type et les bornes des champs aux schémas JSON et à l'adaptateur de la vue. Une entrée positionnelle
peut garder sa signature sur le pont et recevoir un adaptateur MCP distinct. La validation précède l'appel métier.

| C++ exposable en v1 | JSON de l'outil | Valeur observable dans les deux pages |
| --- | --- | --- |
| Booléen, chaîne UTF-8 | Booléen, chaîne | `boolean`, `string` |
| Entier dont le domaine tient dans les entiers exacts de JavaScript, flottant fini | Nombre du type et des bornes déclarés ; un entier exige une valeur entière | `number` |
| Structure décrite, y compris imbriquée | Objet à propriétés nommées ; toute propriété inconnue est refusée | Tuple dans l'ordre des champs |
| Champ `optional<T>` | Propriété facultative, `null` accepté pour l'absence | Valeur de `T` ou `null` à la position du champ |
| `vector<T>` d'un type admis | Tableau JSON ; chaque élément est validé | Tableau typé correspondant pour les nombres, `Array` pour les autres éléments |
| Résultat `void` | Acquittement textuel, sans valeur métier | Promise résolue avec `undefined` |

Les types hors de cette table sont refusés à la compilation, aussi dans un champ ou un conteneur. Cela comprend les
entiers 64 bits, les tableaux de `BigInt`, les données binaires, les flux et les fonctions JavaScript appelées par C++.
Un nombre non fini, un entier hors domaine, un champ requis absent ou une structure au-delà des limites de taille ou de
profondeur est refusé à l'exécution. Les bornes numériques décrites figurent aussi dans le schéma.

Une structure rend son objet dans `structuredContent`. Une autre valeur métier rend un objet à propriété `value` ;
l'`outputSchema` décrit exactement cette enveloppe. L'outil fournit aussi un `content` textuel utile au terminal.
La vue décode le résultat structuré avec le descripteur du résultat : le booléen `false` et la chaîne `"false"`
restent distincts. Un résultat `isError` porte le message et le code métier ; l'adaptateur rejette la Promise avec
ce code. Une erreur de protocole ou un résultat incompatible rejette aussi la Promise.

**Dictionnaires et variantes (version 1.8).** `std::map` et `std::unordered_map` à clé `std::string` sont un objet JSON
dont les membres sont les clés (triées dans un résultat, une clé donnée deux fois est refusée), de schéma
`{"type":"object","additionalProperties":V}` ; la valeur n'est pas `optional`, car un membre `null` et un membre absent
seraient confondus. `std::variant<A, B, ...>` (au moins deux types distincts, ni `std::monostate` ni `optional`) est
`{"index":N,"value":...}`, schéma `oneOf` des alternatives, et se lit côté fenêtre comme `[index, value]`. Pour la vue,
la table de formes gagne `{"m":V}` (liste de couples `[clé, valeur]`, que la vue accepte aussi d'une `Map`) et
`{"v":[...]}` ; les deux pages observent les mêmes valeurs (`mcp-view-specs.mjs`). Les bornes sont celles de tout le
contrat (32 niveaux, 60 000 octets en entrée, 1 MiB en sortie) ; une clé qui n'est pas du texte, une variante d'un seul
type ou répétant un type ne compile pas, pas plus qu'une liste ou un dictionnaire dont les éléments contiennent une variante : les éléments d'une liste du pont de la fenêtre ont des formes qui s'accordent, et la valeur d'une variante prend la forme de son alternative, si bien qu'un agent aurait lu ce que la fenêtre refuse.

**Schémas fournis par l'application (version 1.5).** Un outil du seul catalogue MCP peut donner son `inputSchema` et son
`outputSchema`, recevoir ses arguments en texte JSON et rendre un objet JSON et un texte, pour les valeurs que ce contrat
ne décrit pas (dictionnaires, valeurs de plusieurs types, objets libres). WebFront vérifie l'enveloppe (objet, membres
uniques, UTF-8, limites de taille et de profondeur), pas le schéma : la validation des valeurs revient à la fonction,
ce qui retire pour cet outil la garantie « la validation précède l'appel métier ». Il est `.model` seul : une vue a besoin
des descripteurs. Le contrat typé reste la voie par défaut.

### 4. Transport, authentification et remise du jeton

Le MCP de l'application reprend l'écouteur de l'ADR-025, extrait en composant commun aux deux usages : boucle locale
seule (point 1), écouteur séparé de la page (point 2), jeton de 256 bits comparé à temps constant (point 3), refus de
`Host`, `Origin`, `Sec-Fetch-*` (hors `Sec-Fetch-Mode: cors`, amendement 1.7 de l'ADR-025) et `Content-Type` (point 4), profil Streamable HTTP 2025-11-25 réduit, sessions MCP
bornées et admission bornée (points 6 et 7). Ce qui diffère :

- **Méthodes.** `resources/list` et `resources/read` sont servis, pour les seules ressources `ui://` de la section 5 ;
  `initialize` annonce `tools` et `resources`, et rend le nom et la version de l'application. Une réponse de
  `resources/read` est bornée par une limite que l'application fixe (2 Mio par défaut) ; une vue plus grande est refusée
  à la construction.
- **Remise du jeton.** Par défaut, comme l'ADR-025 : un `mcp.json` en mode 0600 dans le répertoire privé de l'instance,
  hors projet. L'application peut en plus le remettre **par l'environnement aux clients qu'elle lance elle-même**
  (`mcp->clientEnvironment()`, pour un terminal `PtyPage`) : la raison qui a écarté l'environnement dans l'ADR-025, un
  client lancé avant l'application, ne vaut pas pour eux. Chaque activation tire un nouveau jeton de 256 bits auprès de l'OS.
  La v1 exclut le mode sans authentification de l'ADR-026. Depuis la version 1.7,
  l'application peut fournir le jeton (`Options::token`, règle de forme de l'ADR-026) ; il survit alors au redémarrage et
  la fermeture ne le révoque pas : à elle de le garder secret et de le changer. Par défaut rien ne change. À port identique, la configuration de la
  première activation doit être refusée après redémarrage. Le secret reste hors journaux, URL et pages. La façade applicative et la façade développeur
  possèdent chacune leur répertoire privé, y compris si elles tournent dans le même processus.
- **Port.** Attribué par l'OS ou choisi par l'application, avec les règles de #617. `mcp->url()` le donne.

### 5. Vues MCP Apps

Une vue est une page de l'application, construite pour être servie comme ressource :

```cmake
webfront_mcp_view(MyApp NAME measure ENTRY ui/views/measure.html)
```

- La construction produit **un seul fichier HTML** : scripts, styles, polices et images en ligne, adaptateur MCP Apps compris.
  Il est servi sous `ui://<nom de l'application>/<nom de la vue>` avec le type `text/html;profile=mcp-app`.
- `_meta.ui.csp` est vide par défaut : aucune connexion ni ressource externe. L'application peut déclarer des domaines
  (`connectDomains`, `resourceDomains`) dans l'appel CMake ; la boucle locale n'y est jamais acceptée (voir « Possibilités
  comparées »). `_meta.ui.permissions` est vide par défaut.
- Un outil désigne sa vue par `.view = "measure"`, qui devient `_meta.ui.resourceUri`.
- **Annonce selon le client.** Une session MCP dont le client n'a pas déclaré `io.modelcontextprotocol/ui` avec ce type
  dans `capabilities.extensions` ne reçoit ni `_meta.ui` ni les outils sans `"model"`, et un appel à un tel outil y est un
  outil inconnu : le catalogue de cette session reste textuel. Un client de terminal (Claude Code, Codex, OpenCode)
  voit donc exactement les outils `.model`, avec leur `content` textuel.

### 6. Adaptateur JavaScript de la vue

Le bundle de la vue contient l'adaptateur MCP Apps ; une application qui sert seulement la fenêtre garde le
`WebFront.js` du cœur et son budget [ADR-016](ADR-016-bootstrap-comme-socle.md). Le point d'entrée de la vue expose
`webFront.cppFunction` et `webFront.ready`. La vue consomme une table de conversion produite depuis les mêmes
descripteurs C++ que le catalogue (nom d'outil, types d'entrée et de sortie, champs récursifs et leur ordre) ; le
serveur reste seul à vérifier les bornes. Le service l'écrit dans le document au moment où il construit la ressource,
à l'ouverture : elle ne peut pas différer du catalogue servi, et un descripteur modifié ne demande pas de reconstruire
la vue. La vue livre donc cette table dans son HTML et peut convertir les résultats même quand l'hôte l'affiche après
l'appel qui les a produits. L'adaptateur est un script JavaScript (`js/mcp/WebFrontView.js`, déclarations à côté) que
`webfront_mcp_view` place là où la page charge `/WebFront.js` : la même page sert la fenêtre et la vue.

L'adaptateur échange du JSON-RPC avec le cadre parent sur `postMessage`, vérifie la source des messages et associe
chaque réponse à sa requête. `ready` se résout après négociation de version par `ui/initialize` et envoi de
`ui/notifications/initialized`. Le résultat initial et un `tools/call` lancé par un bouton suivent les mêmes règles
de conversion (section 3). `webFront.host` donne les capacités négociées, le contexte d'affichage et ses changements,
ainsi que les événements d'entrée, de résultat et d'annulation. Les commandes de l'hôte, dont `openLink`, rejettent
leur Promise si la capacité correspondante est absente. La lecture d'état passe par un outil visible de la vue.

`ui/resource-teardown` termine l'adaptateur, règle les attentes encore en cours par un rejet, puis répond à l'hôte.
Un hôte peut aussi cesser de répondre sans envoyer cette requête. L'initialisation et chaque appel ont une échéance
finie et configurable ; son expiration rejette la Promise (`webfront.timeout`) et écarte la réponse tardive.
La fermeture locale d'une vue ne garantit pas l'annulation d'un effet déjà admis par le serveur.

### 7. Appels en cours, écritures et arrêt

Le service possède chaque appel MCP admis, ses arguments décodés, son contexte et son résultat jusqu'à terminaison.
Il enregistre le travail dans la portée que l'application draine (ADR-006). Le worker HTTP transmet l'appel au
contexte de l'application et libère le verrou de session avant d'en attendre le résultat. Le callback synchrone doit
rendre la main rapidement. Un callback qui attend un événement peut rendre un `ResultTask<R>` (aussi pour `void`) ;
il observe le jeton d'arrêt de l'appel. La durée de vie de `mcp::Call` couvre cette attente.

La fermeture du service suspend l'admission et demande l'arrêt des appels ; la fermeture ou l'éviction d'une session
demande l'arrêt des siens. Une annulation reçue pour une requête ou son échéance demande aussi l'arrêt. Une seule
terminaison est publiée ; les réponses tardives sont écartées. La demande d'arrêt est utilisable depuis un callback.
La jointure et la destruction du propriétaire ont lieu hors du contexte qui exécute les callbacks, avant de libérer
l'état métier. L'arrêt de l'application doit déclencher ce même drainage, y compris si un handle de service subsiste.

`setWritesAllowed(false)` ferme l'admission des outils déclarés en écriture inconditionnelle, catégorie par défaut ; le contrôle est effectué
sur le contexte applicatif juste avant de démarrer le callback, y compris pour un appel déjà en file. Une écriture
déjà commencée peut aller à son terme. `.readOnly` déclare un outil de lecture et fournit son `readOnlyHint`.
Une opération mixte sépare ses étapes et vérifie le droit au moment de la modification ; seul un outil entièrement
en lecture peut porter le hint. Pour `bench_run`, le verdict du banc reste consultable lorsque la personne garde
la main. Son adaptateur doit pouvoir rendre ce verdict et expliquer le refus du chargement facultatif. Pour garder ce nom public, l’auteur déclare explicitement un outil à effets conditionnels,
annoncé avec `readOnlyHint: false`.
Cet adaptateur MCP peut commencer la lecture lorsque les écritures sont coupées. Il relit l'autorisation via
`mcp::Call` juste avant la mutation et applique la décision sur le même contexte sérialisé que l'interrupteur.
La recette vérifie les deux positions de l'interrupteur.

### 8. Visibilité et journal

L'hôte relaie les appels. `.app` et `.model` indiquent le public déclaré d'un outil. Même chez un hôte conforme,
une vue peut appeler un outil à son initialisation. `mcp::Call` et `onCall` indiquent la session observée et
la visibilité déclarée ; le nom fourni par le client est déclaratif. Un journal peut afficher outil, durée et
succès ou code d'erreur, avec les arguments masqués par défaut. Une décision humaine requise par une opération
est recueillie par l'application sur un canal qu'elle contrôle. Le registre de développement indique les publics
déclarés. Les refus d'authentification HTTP n'atteignent pas l'observateur métier.

**Ouverture d'une session (version 1.6).** `Options::onSession` rapporte, sur le contexte de l'application, le numéro de
session, le nom et la version que le client déclare, et les en-têtes de l'`initialize` que l'application a nommés. Ces
valeurs sont déclaratives, bornées et nettoyées ; les en-têtes qui portent un secret ou l'identifiant de session sont
refusés. Elles ne participent pas à l'admission.

### 9. Hors périmètre : hôtes web et MCP distant

Claude sur le web, ChatGPT ou Microsoft 365 Copilot appellent le serveur depuis leurs propres machines : ils n'atteignent
pas la boucle locale de l'utilisateur. Leur servir un MCP de l'application demande un écouteur HTTPS public et
l'authentification des clients que la spécification MCP prévoit (OAuth 2.1, métadonnées de ressource protégée), donc la
décision dédiée qu'annonçait l'ADR-025. Elle concernera aussi les espaces (`WebFront::Space`) d'une application servie en
ligne, comme le mode SaaS de SiliconForge. Le transport stdio, retiré par l'ADR-025, n'est pas réintroduit : un hôte qui
ne lance que des serveurs locaux en stdio n'est pas atteint par cette décision.

## Modèle de menace : ce qui s'ajoute

Les menaces de l'ADR-025 valent pour l'écouteur. S'ajoutent :

| Menace et gravité | Mesures | Risque résiduel |
| --- | --- | --- |
| Service réseau dans le produit livré — élevée | Boucle locale seule ; écouteur ouvert seulement par `serve` ; aucune fonction exposée sans déclaration. | Un processus local du même utilisateur qui lit `mcp.json` ou l'environnement d'un client agit comme l'agent. |
| Jeton hérité par les commandes de l'agent — moyenne | Remise par l'environnement réservée aux clients que l'application lance, sur décision de l'application. | Toute commande lancée par ce client hérite du jeton ; c'est voulu quand l'agent doit s'en servir, et à documenter. |
| Contournement de la visibilité — moyenne | Outils sans `"model"` absents des sessions sans extension UI ; autorité au jeton ; écritures refusables en bloc (section 7). | Un client qui déclare l'extension sans être un hôte conforme appelle les outils `.app`. |
| Injection de consignes par les résultats — élevée | Hors du ressort de WebFront : les résultats viennent de l'application. Documentation : un texte produit par l'utilisateur ou par un programme simulé (liaison série, fichier) est une donnée. | Le modèle peut suivre un texte qu'un résultat lui rapporte. |
| Vue qui modifie le contexte du modèle — moyenne | `ui/update-model-context` et `ui/message` passent par l'hôte, qui les soumet à ses règles ; la vue est du contenu de l'application. | Une vue compromise par une dépendance embarquée parle au modèle. |
| Épuisement par les ressources | Taille du HTML et taille de la réponse JSON bornées, nombre de requêtes simultanées limité. | Plusieurs lectures peuvent consommer le budget des workers. |

## Migration

1. **Transport commun.** Extraire l'admission HTTP et le routage des sessions. En développement, faire tourner les
   deux façades ensemble : vérifier leurs catalogues, le rejet croisé des jetons et identifiants de session, puis fermer
   l'une et appeler l'autre. En distribution, compiler le MCP applicatif et vérifier séparément que l'inclusion du
   point d'entrée d'automatisation échoue. Rejouer les tests des contrôles HTTP de l'ADR-025 pour les deux façades.
2. **Premier jalon produit : une mesure de bout en bout.** Dès la première itération, choisir un hôte de bureau
   cible (VS Code avec GitHub Copilot est le premier candidat). Construire la vue avec la commande CMake, charger un
   produit de distribution sur loopback, appeler `measure` depuis la conversation et afficher valeur et unité. Relancer
   la mesure avec le bouton de la vue sur la même simulation que la fenêtre. Un client de terminal reçoit un résultat
   textuel exploitable et n'accède à aucun outil réservé aux vues. Exécuter d'abord la recette automatisée sur l'hôte
   de référence du SDK, puis consigner l'hôte de bureau, sa version, la plateforme, la date et le résultat avant de
   figer l'API publique des vues. Une ligne de cette matrice engage seulement la configuration essayée.
3. **Migration du premier consommateur.** Conserver les noms publics et les comportements des clients existants de
   SiliconForge. `load_firmware(path, run)` résout un chemin du projet ; `sf.loadFirmware(name, bytes)` reçoit les
   octets de la fenêtre. Deux adaptateurs gardent ces contrats et partagent le chargement métier. Tester `bench_run`
   avec et sans chargement, écritures permises et refusées. Retirer le serveur propre après ces recettes et les
   tests MCP du consommateur. Étendre ensuite la matrice des hôtes dans `PROJECT_STATUS.md`.

## Critères d'acceptation complémentaires

- Sur une opération partagée, refuser une page ordinaire, admettre la fenêtre prouvée et le client MCP authentifié.
  Vérifier une exigence composée avec `when`, un outil MCP seul et un callback réservé à la page.
- Générer schéma, bundle et descripteur depuis un exemple ; après modification d'un champ imbriqué, les reconstruire.
  Exécuter les mêmes assertions JavaScript dans la fenêtre et dans l'iframe : tuple imbriqué, vecteur numérique typé,
  absence optionnelle, `false`, `"false"`, `void` et erreur métier. Rejeter avant exécution un argument hors bornes ;
  refuser à la compilation un type exclu, y compris imbriqué.
- Fermer une vue pendant un appel ; couvrir aussi un hôte silencieux, une capacité absente et une réponse tardive. Vérifier qu'un appel automatique au chargement de la vue n'est jamais attribué à une personne.
  Suspendre une mesure puis arrêter l'application : vérifier que l'appel est drainé avant destruction de ses
  dépendances. Couper les écritures pendant qu'un appel attend son tour et vérifier son refus sans effet.
- Relancer le service sur le même port et refuser l'ancien jeton. Garder les vues en ressources embarquées, bornées
  aussi après sérialisation JSON, et vérifier le budget du cœur avec `MinimalCoreAssets`.

## Conséquences

L'auteur d'une UI peut livrer ensemble l'opération C++, le résultat destiné au modèle et la vue qui permet de poursuivre
le travail dans la conversation. Il entretient un seul contrat lorsque les interfaces coïncident et teste les adaptateurs
nécessaires lorsqu'elles diffèrent. Le coût porte sur un service réseau dans le produit, un sous-ensemble typé à maintenir
sur deux protocoles et des essais de compatibilité datés. L'absence de flux et de poussée d'état limite les vues qui
doivent se rafraîchir en continu. L'hébergement distant relève de la décision prévue en section 9.

## Références

- [ADR-003](ADR-003-protocole-binaire-et-bornes.md), [ADR-004](ADR-004-appels-asynchrones-et-erreurs.md),
  [ADR-006](ADR-006-taches-structurees-et-arret.md), [ADR-008](ADR-008-contenu-de-confiance-et-origines.md),
  [ADR-017](ADR-017-acces-direct-aux-frontends.md), [ADR-019](ADR-019-developpement-automatisable-et-agents.md),
  [ADR-025](ADR-025-mcp-http-dans-l-application.md), [ADR-027](ADR-027-inspecteurs-de-l-etat-de-l-application.md),
  [ADR-029](ADR-029-en-tete-leger-du-bridge.md), [BRIDGE_TYPES](../BRIDGE_TYPES.md), [AUTOMATION](../AUTOMATION.md).
- SiliconForge : [ADR 0011, l'agent agit sur la fenêtre par MCP](https://github.com/ambroise-leclerc/SiliconForge/blob/develop/docs/adr/0011-agent-mcp.md),
  [ADR 0012, double nature et mode SaaS](https://github.com/ambroise-leclerc/SiliconForge/blob/develop/docs/adr/0012-double-nature-et-mode-saas.md),
  [AGENT-MCP](https://github.com/ambroise-leclerc/SiliconForge/blob/develop/docs/AGENT-MCP.md).
- [MCP Apps, spécification stable du 2026-01-26](https://github.com/modelcontextprotocol/ext-apps/blob/main/specification/2026-01-26/apps.mdx),
  [vue d'ensemble et hôtes](https://modelcontextprotocol.io/extensions/apps/overview),
  [SEP-1865](https://modelcontextprotocol.io/seps/1865-mcp-apps-interactive-user-interfaces-for-mcp).
- [MCP 2025-11-25, transports](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports).
