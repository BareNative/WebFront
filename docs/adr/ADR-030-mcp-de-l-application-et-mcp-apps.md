# ADR-030 : Un MCP de l'application, distinct de l'automatisation développeur, et ses vues MCP Apps

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-08 | Proposée | Ambroise Leclerc | Issue #833. Décision initiale : WebFront sert, à la demande de l'application et en distribution aussi, un MCP qui expose ses propres fonctions (« MCP de l'application »), distinct de l'automatisation de l'ADR-019/025 ; une fonction se déclare une fois pour trois publics (la page, le modèle, une vue MCP Apps) ; ses arguments sont une structure décrite ; les vues sont des ressources `ui://` produites à la construction ; `WebFront.js` gagne un transport `postMessage` pour elles ; la provenance d'un appel n'est garantie que par la visibilité de l'outil ; le MCP distant reste hors périmètre. | Branche `833-application-mcp` |

## État et portée

**Proposée le 2026-12-08.** Cette décision ne modifie ni l'automatisation développeur ([ADR-019](ADR-019-developpement-automatisable-et-agents.md),
[ADR-025](ADR-025-mcp-http-dans-l-application.md), [ADR-026](ADR-026-configuration-mcp-persistante.md)), ni le codec binaire
([ADR-003](ADR-003-protocole-binaire-et-bornes.md)), ni le contrôle d'origine du pont ([ADR-008](ADR-008-contenu-de-confiance-et-origines.md)).
Elle reprend l'écouteur, l'authentification et les refus de l'ADR-025 pour un second usage, et elle étend l'enregistrement
des fonctions (`cppFunction`) et `WebFront.js`. Le MCP distant (HTTPS, authentification des clients) reste hors périmètre,
comme dans l'ADR-025 : il demande sa propre décision, que les hôtes web exigent (section 9).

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

Ce modèle reprend presque mot pour mot celui du pont : une page qui appelle des fonctions C++ nommées. Les hôtes annoncés
comprennent Claude, Claude Desktop, VS Code (GitHub Copilot), Microsoft 365 Copilot, Goose, Postman et MCPJam.
Le SDK officiel est en TypeScript ; aucune bibliothèque C++ n'offre ces vues aujourd'hui.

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
| **Un MCP de l'application dans WebFront, sur l'écouteur de l'ADR-025, avec des vues MCP Apps** | Une déclaration par fonction, des contrôles audités une fois, un seul exécutable, distribution possible. | Un service réseau dans le produit livré ; une partie du pont seulement traverse MCP (section 3). | **Retenue.** |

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
- Il vit autant que l'objet rendu par `serve` : sa destruction ferme l'écouteur, révoque le jeton et retire le fichier de
  configuration (section 4).
- Sans appel à `serve`, rien n'est écouté ; avec lui, seules les fonctions exposées explicitement (section 2) sont des
  outils. Une fonction enregistrée pour la page seule ne l'est jamais.

### 2. Une déclaration, trois publics

L'enregistrement d'une fonction dit qui peut l'appeler :

```cpp
app.cppFunction("sf.measure", measure,
                webfront::mcp::expose{.model = true, .app = true, .readOnly = true,
                                      .description = "Measure duty cycle, frequency or period on a pin"});
```

- **La page** (le pont) : toujours, comme aujourd'hui, sous les exigences d'appelant éventuelles (`callers::Requirement`).
- **Le modèle** (`.model`) : l'outil est annoncé au client MCP avec `"model"` dans sa visibilité. `.description` est
  obligatoire : c'est ce que lit le modèle.
- **Une vue MCP Apps** (`.app`) : l'outil porte `"app"` dans sa visibilité ; une vue peut l'appeler.
- `.readOnly` devient l'annotation `readOnlyHint` de l'outil, et permet à l'application de couper en bloc les écritures
  (section 7). `.view` désigne la vue que l'hôte affiche pour le résultat (section 5).

Le nom de l'outil est le nom de la fonction ; les noms réservés (`webfront.*`, `wfBind.*`) restent refusés.

### 3. Ce qui traverse MCP

- **Arguments.** Une fonction exposée au modèle ou à une vue prend **une structure décrite** (`bridge::Struct<T>`), ou
  aucun argument. Son `inputSchema` est produit à la compilation : un objet dont les propriétés sont les champs, les
  bornes des champs numériques deviennent `minimum` et `maximum`, un `std::optional` n'est pas requis, une structure
  imbriquée est un sous-objet, un conteneur un tableau. Les paramètres positionnels n'ont pas de nom : leur exposition
  est refusée à la compilation.
- **Résultat.** Une structure décrite devient `structuredContent`, avec son `outputSchema`, et un `content` textuel (le
  JSON de la structure, ou le texte que fournit la fonction). Un scalaire ou une chaîne devient le `content` seul. Un
  échec (`BridgeError` ou exception) devient un résultat `isError` avec son code, comme dans l'ADR-025.
- **Hors périmètre de cette version.** Les flux (`cppStream`), les fonctions JavaScript que C++ appelle (`jsFunction`)
  et les données binaires (`std::byte`, images) ne traversent pas MCP : leur exposition est refusée à la compilation.
  Un conteneur de nombres devient un tableau JSON, borné par la taille des messages. Les ressources binaires et la
  diffusion de résultats partiels demandent une évolution propre.
- **Appelant.** Une fonction qui reçoit l'appelant du pont (`UI`) ne peut pas être exposée : un appel MCP n'a pas de vue.
  Elle peut recevoir à la place `const webfront::mcp::Call&` (session MCP, nom du client, provenance de la section 6).
  Une exigence d'appelant fondée sur la vue (`isLocalClient`, preuve de vue) est incompatible avec `.model` ou `.app` :
  l'enregistrement qui combine les deux lève `std::invalid_argument`.
- **Mêmes bornes.** Les arguments sont validés avant l'appel comme sur le pont (bornes, champs manquants ou en trop,
  profondeur), et la fonction s'exécute sur le contexte où elle s'exécuterait pour la page ([ADR-006](ADR-006-taches-structurees-et-arret.md),
  [ASYNC_EXECUTION](../ASYNC_EXECUTION.md)).

### 4. Transport, authentification et remise du jeton

Le MCP de l'application reprend l'écouteur de l'ADR-025, extrait en composant commun aux deux usages : boucle locale
seule (point 1), écouteur séparé de la page (point 2), jeton de 256 bits comparé à temps constant (point 3), refus de
`Host`, `Origin`, `Sec-Fetch-*` et `Content-Type` (point 4), profil Streamable HTTP 2025-11-25 réduit, sessions MCP
bornées et admission bornée (points 6 et 7). Ce qui diffère :

- **Méthodes.** `resources/list` et `resources/read` sont servis, pour les seules ressources `ui://` de la section 5 ;
  `initialize` annonce `tools` et `resources`, et rend le nom et la version de l'application. Une réponse de
  `resources/read` est bornée par une limite que l'application fixe (2 Mio par défaut) ; une vue plus grande est refusée
  à la construction.
- **Remise du jeton.** Par défaut, comme l'ADR-025 : un `mcp.json` en mode 0600 dans le répertoire privé de l'instance,
  hors projet. L'application peut en plus le remettre **par l'environnement aux clients qu'elle lance elle-même**
  (`mcp->clientEnvironment()`, pour un terminal `PtyPage`) : la raison qui a écarté l'environnement dans l'ADR-025, un
  client lancé avant l'application, ne vaut pas pour eux. Un jeton fixé par l'application (client configuré à la main)
  est accepté s'il compte au moins 32 caractères ; il n'apparaît jamais dans un journal ni dans la page.
- **Port.** Attribué par l'OS ou choisi par l'application, avec les règles de #617. `mcp->url()` le donne.

### 5. Vues MCP Apps

Une vue est une page de l'application, construite pour être servie comme ressource :

```cmake
webfront_mcp_view(MyApp NAME verdict ENTRY ui/views/verdict.html)
```

- La construction produit **un seul fichier HTML** : scripts, styles, polices et images en ligne, `WebFront.js` compris.
  Il est servi sous `ui://<nom de l'application>/<nom de la vue>` avec le type `text/html;profile=mcp-app`.
- `_meta.ui.csp` est vide par défaut : aucune connexion ni ressource externe. L'application peut déclarer des domaines
  (`connectDomains`, `resourceDomains`) dans l'appel CMake ; la boucle locale n'y est jamais acceptée (voir « Possibilités
  comparées »). `_meta.ui.permissions` est vide par défaut.
- Un outil désigne sa vue par `.view = "verdict"`, qui devient `_meta.ui.resourceUri`.
- **Annonce selon le client.** Une session MCP dont le client n'a pas déclaré `io.modelcontextprotocol/ui` avec ce type
  dans `capabilities.extensions` ne reçoit ni `_meta.ui` ni les outils sans `"model"`, et un appel à un tel outil y est un
  outil inconnu : aucune vue ne peut exister dans cette session. Un client de terminal (Claude Code, Codex, OpenCode)
  voit donc exactement les outils `.model`, avec leur `content` textuel.

### 6. `WebFront.js` dans une vue

`WebFront.js` choisit le transport `mcp-app` quand la page est chargée comme vue (marque de construction de la section 5) :

- `webFront.ready` est résolu après `ui/initialize` et l'envoi de `ui/notifications/initialized` ; `webFront.host`
  expose `hostContext` (thème, mode d'affichage, dimensions, langue) et ses changements.
- Un appel `cppFunction` de la page devient un `tools/call` relayé par l'hôte, pour les seules fonctions `.app`. La page
  appelle avec la même forme que dans la fenêtre (le tuple des champs de la structure décrite) : la table des noms de
  champs, connue à la compilation par `bridge::Struct`, est embarquée dans la vue et fait la conversion. Les contrats de
  l'[ADR-004](ADR-004-appels-asynchrones-et-erreurs.md) restent : Promise systématique, échec si l'hôte coupe le canal.
- Les notifications de l'hôte (`tool-input`, `tool-input-partial`, `tool-result`, `tool-cancelled`) sont des
  événements de `webFront.host` ; le `structuredContent` du résultat arrive sous la forme de la structure décrite.
- `webFront.host.message()`, `updateModelContext()`, `requestDisplayMode()` et `openLink()` sont les requêtes de la vue.
- C++ ne peut pas appeler la vue : pas de `jsFunction`, pas de flux, pas de watch. Une vue qui suit un état le relit par
  un outil `.app`. Le pont binaire n'est pas utilisé.

### 7. Provenance et contrôle humain

Le serveur ne voit que des `tools/call` ; l'hôte relaie ceux de la vue comme ceux du modèle, sans marque. La provenance
que donne `mcp::Call` est donc seulement celle que garantit la visibilité :

- un outil `.app` sans `.model` : `Provenance::view` ;
- un outil `.model` sans `.app` : `Provenance::model` ;
- un outil des deux : `Provenance::unknown`.

Une application qui doit distinguer l'agent et la personne (journal, interrupteur qui coupe l'agent) déclare deux
fonctions. Cette provenance repose sur un hôte conforme : un client MCP authentifié qui ignore la visibilité appelle ce
qu'il veut. La visibilité est une ergonomie, l'autorité reste le jeton.

`mcp->setWritesAllowed(false)` refuse tout outil sans `.readOnly`, avant l'appel, avec un résultat `isError` dont le
message dit pourquoi ; les lectures restent servies. C'est l'équivalent générique de « Let the agent drive » de
SiliconForge.

### 8. Journal

Chaque appel (outil, provenance, durée, succès ou code d'erreur, sans les arguments par défaut) peut être observé par
l'application (`mcp->onCall(...)`), pour l'afficher. Les refus d'authentification n'atteignent pas cet observateur,
comme dans l'ADR-025. Le registre des fonctions de l'ADR-027 montre en développement, pour chaque fonction, ses publics.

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
| Épuisement par les ressources — faible | Taille des vues bornée à la construction et à la lecture. | — |

## Migration

1. **ADR** : cette décision, relue et acceptée avant le code.
2. **Écouteur commun** : extraire de `automation/McpHttp.hpp` l'écouteur, l'authentification et les refus, sans changer
   le comportement de l'automatisation ; ses tests de sécurité passent inchangés.
3. **MCP de l'application sans vues** : `mcp::serve`, `mcp::expose`, schémas depuis `bridge::Struct`, `mcp::Call`,
   `setWritesAllowed`, `onCall`. SiliconForge, premier consommateur, retire son `Mcp.hpp` et passe à la révision
   2025-11-25 ; ses tests MCP et ses clients de terminal (Claude Code, Codex, OpenCode) servent de recette.
4. **Vues** : `resources/*`, `webfront_mcp_view`, transport `mcp-app` de `WebFront.js`, un exemple dans `examples/`.
5. **Matrice des hôtes** : pour chaque hôte annoncé, vérifier qu'il se connecte à un serveur HTTP sur la boucle locale
   et affiche la vue ; consigner le résultat daté dans `PROJECT_STATUS.md`.

## Critères d'acceptation

- Une application de distribution (`WEBFRONT_DISTRIBUTION=1`) compile avec `mcp::serve` et sans l'automatisation.
- Un client MCP standard fait `initialize`, `tools/list` et `tools/call` sur une fonction exposée ; l'`inputSchema`
  porte les noms et les bornes de la structure décrite, et une valeur hors bornes est refusée sans appel.
- Une fonction à paramètres positionnels, à flux ou qui reçoit `UI`, déclarée `.model` ou `.app`, ne compile pas ; une
  exigence de vue combinée à `.model` lève `std::invalid_argument`.
- Un client sans l'extension UI ne voit ni `_meta.ui` ni outil sans `"model"`, et l'appel d'un tel outil échoue.
- Un hôte de référence (l'hôte d'exemple du SDK `ext-apps`, puis au moins un hôte de la matrice) affiche une vue, et la
  vue appelle un outil `.app` avec le même code de page que dans la fenêtre.
- Les tests de sécurité de l'ADR-025 passent sur l'écouteur commun, pour les deux usages.
- SiliconForge passe ses tests MCP sur ce service, sans serveur propre.

## Conséquences

- **Bénéfice :** une application C++ écrite une fois a une fenêtre native, un service web et des vues dans les
  conversations des hôtes MCP ; les contrôles du MCP sont écrits et audités une fois ; une fonction n'est déclarée
  qu'une fois pour la page, le modèle et la vue.
- **Coût accepté :** un service réseau dans le produit livré ; une API d'exposition et un transport de plus dans
  `WebFront.js` ; une seule structure décrite par fonction exposée, là où le pont admet des paramètres positionnels.
- **Limite :** dans une vue, ni flux, ni appel de C++ vers la page, ni état poussé ; une animation continue s'y fait par
  relecture. Les hôtes web attendent la décision sur le MCP distant.
- **Risque :** que la spécification MCP Apps évolue vite ; WebFront suit la version stable datée et l'annonce dans
  `ui/initialize`, et une application épingle WebFront.

## Prescriptions d'implémentation et de génération de code

- Ne jamais exposer une fonction par défaut, ni en masse : chaque exposition est un `mcp::expose` écrit.
- Ne pas déduire la provenance d'autre chose que la visibilité ; ne pas lire `clientInfo` comme une preuve d'identité.
- Ne pas ajouter `127.0.0.1`, `localhost` ni un domaine générique aux domaines CSP d'une vue.
- Garder `resources/read` aux seules vues déclarées ; aucune ressource lue depuis le système de fichiers à l'exécution.
- Une fonction exposée rend toujours un `content` textuel utile, même quand une vue l'affiche.
- Toute ouverture vers l'extérieur de la boucle locale passe par la décision dédiée (section 9).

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
