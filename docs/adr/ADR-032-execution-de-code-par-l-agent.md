# ADR-032 : Exécution de code par l'agent dans le MCP de l'application, dans un Worker isolé d'une vue web

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-15 | Proposée | Ambroise Leclerc | Décision initiale : l'application peut offrir à un agent d'exécuter un script JavaScript qui appelle les outils de son MCP ; le script tourne dans un Worker, dans un iframe isolé, dans une vue web de l'application ; aucun autre moteur (#943, épique #942). | Branche `943-adr-032-code-mode` |
| 1.1 | 2026-12-16 | Proposée | Ambroise Leclerc | Exécuteur C++ (#947) : l'interface du moteur (`Engine`, `Channel`), une exécution qui rapporte une seule fois, les codes d'erreur (ceux du pont quand ils disent la cause, `webfront.code.*` sinon), `Call::execution` et `CallReport::execution` et `nested`, l'échéance appliquée par l'appelant qui attend. | Branche `947-code-executor` |
| 1.2 | 2026-12-16 | Proposée | Ambroise Leclerc | Bac à sable dans la page (#948) : protocole entre le Worker, le cadre, la page et le C++ ; document, politique et nonce servis par un relais ; scripts livrés comme littéraux d'un en-tête hors du cœur ; premiers essais sous WebKitGTK. | Branche `948-code-sandbox` |
| 1.3 | 2026-12-16 | Proposée | Ambroise Leclerc | Choix de la vue par la preuve (#949) et outils `code_read`, `code_run`, `code_api` activés explicitement, offerts par client (#950). | Branche `950-code-tools` |
| 1.4 | 2026-12-16 | Proposée | Ambroise Leclerc | Essais de l'exécuteur (#951, #952) : isolation qualifiée sur WebKitGTK et CEF, rejeu du protocole sans modèle, écarts constatés. Reste ouverte l'acceptation : essais avec un client et un modèle, WKWebView et WebView2, adoption par un consommateur réel. | Branche `952-code-example-and-measures` |
| 1.5 | 2026-12-16 | Proposée | Ambroise Leclerc | Essais de la story d'acceptation (#942, #952) : isolation qualifiée aussi sur WKWebView et WebView2, fenêtre visible puis cachée ; allocation sans fin observée sur chaque moteur ; essais avec deux clients et leurs modèles ; adoption par un consommateur. Un résultat imbriqué sur plus de 31 niveaux est refusé (la réponse qui l'enveloppe en compte 32). | Branches `942-code-qualification` et `942-trials` |
| 1.6 | 2026-12-16 | Acceptée | Ambroise Leclerc | Acceptation (#942) : la mémoire non bornée du script est consignée comme limite, telle que mesurée par moteur, et le critère « l'application reste utilisable » ne couvre pas la perte ou le blocage du processus web par une allocation sans fin ; la reprise est suivie par #994. | Branche `942-trials` |

## État et portée

**Proposée** le **2026-12-15** (version 1.0), sans code. **Acceptée** le **2026-12-16** (version 1.6) après les essais sur
chaque moteur (#951), les mesures contre l'appel direct et le mode code d'un client (#944, #952) et l'adoption par un
consommateur. L'acceptation porte sur une limite : **la mémoire du script n'est pas bornée, et une allocation sans fin peut
coûter à l'application sa fenêtre** (voir « Essais et écarts »). La reprise après la perte du processus web est suivie par
[#994](https://github.com/BareNative/WebFront/issues/994).

Elle étend le MCP de l'application de l'[ADR-030](ADR-030-mcp-de-l-application-et-mcp-apps.md) d'un **exécuteur** : un
outil qui reçoit un script écrit par le modèle, l'exécute, laisse le script appeler les outils exposés par l'application,
et ne rend au modèle que le résultat du script. L'exécuteur est facultatif et inactif par défaut. Un MCP de l'application
qui ne l'active pas sert exactement le catalogue actuel.

Hors périmètre : tout autre moteur JavaScript et l'exécution sans moteur web ; l'exécution de TypeScript en distribution
(le compilateur appartient à l'environnement développeur : le script est du JavaScript, guidé par des déclarations
TypeScript) ; le MCP distant (ADR-030, section 9) ; l'automatisation développeur (ADR-019, 025, 026).

## Contexte

### Le mode code, côté client et côté serveur

Un agent qui dispose de nombreux outils paie deux fois : le catalogue entre dans chaque tour, et chaque résultat
intermédiaire traverse le modèle avant que celui-ci décide de l'appel suivant. Une boucle (« mesurer onze positions »)
coûte donc autant de tours que d'itérations. Le **mode code** déplace la boucle hors du modèle : celui-ci écrit un programme
qui appelle les outils, boucle, filtre, et ne rend que ce qui est utile.

Trois réalisations existent. Le Code Mode de Cloudflare et celui de Goose exposent les outils comme une API typée à un
programme que le serveur ou l'agent exécute. Le Programmatic Tool Calling d'Anthropic
([documentation](https://platform.claude.com/docs/en/agents-and-tools/tool-use/programmatic-tool-calling)) mesure environ
38 % de tokens d'entrée en moins sur un agent à 75 outils, et 8 % de coût en plus sur des tâches à un ou deux appels
séquentiels par tour : le gain vient des boucles et du filtrage, la perte des tâches courtes. Claude Code et Codex ont un
mode code expérimental, désactivé par défaut, dont la documentation ne dit pas ce qu'un script y reçoit d'un outil MCP
(`structuredContent` ou texte) : la story #944 le relève.

### Ce que WebFront a déjà

- `mcp::serve` (ADR-030) : écouteur loopback, jeton, catalogue négocié par session, admission des appels et leur
  rapport à `Options::onCall` (`CallReport`).
- La coupure des écritures (`setWritesAllowed`, section 7 de l'ADR-030), contrôlée sur le contexte de l'application juste
  avant le callback ; `.readOnly` et `writesConditionally` classent un outil.
- Des appels possédés et joints par l'application (`PendingCall`, `performCall`, ADR-006).
- Une preuve de vue (`webfront::ViewProofs`, `UI::viewId()`, ADR-031) qui dit quelle vue montée par l'application parle, et
  non ce que la page déclare.
- Des vues cachées pour deux frontends (`EmbeddedFrontendOptions::visible = false`, WKWebView et WebView2).

### Constats sur une application réelle

Sur SiliconForge, premier consommateur : un balayage de 11 positions représente 33 appels et 33 000 caractères de résultats
pour 0,6 s d'exécution, tous relayés par le modèle. Le catalogue est modeste à cette échelle (23 outils, 11 000
caractères) : le gain attendu vient des boucles et du filtrage, non de la taille du catalogue. Aucun de ces 23 outils
n'annonce de schéma de sortie, si bien qu'un script devrait en deviner la forme : #945 s'en charge, et sert aussi les
clients qui ont leur propre mode code.

Un prototype hors du dépôt, essayé le 2026-12-15 dans WKWebView (macOS 27.2.1) et Chrome 156, avec des outils simulés dans
la page, a tenu ses refus : origine opaque ; `fetch`, `importScripts`, WebSocket, EventSource et IndexedDB refusés (un témoin
hors du cadre atteignant bien le serveur) ; boucle infinie arrêtée à l'échéance sans bloquer la page plus de 5 ms ; 1 000
appels successifs en 136 ms et 55 ms. Le vrai pont n'est pas dans ces mesures. WebView2, WebKitGTK et CEF restent à essayer :
ce prototype ne prouve rien pour eux.

## Possibilités comparées

| Voie | Intérêt | Limites | Position |
| --- | --- | --- | --- |
| Statu quo : l'agent appelle chaque outil, résultat par résultat | Aucun travail ; chaque appel passe par le modèle, donc sous contrôle. | Une boucle coûte un tour et un résultat par itération. | Reste la voie par défaut. |
| Laisser le mode code du client faire | Aucun code dans WebFront. | Désactivé par défaut et expérimental ; seulement chez les clients qui en ont ; forme des résultats reçue non documentée. | Servi par le catalogue typé de #945, sans exécuteur. |
| Moteur JavaScript embarqué (QuickJS, Boa, V8…) | Aucune dépendance à une vue ; démarrage rapide. | Un moteur de plus dans le produit livré, ses mises à jour de sécurité, une surface d'attaque d'un moteur dont l'application n'a pas l'usage ; contraire à la ligne du projet : le C++ accède à JavaScript par le moteur web de la plateforme. | **Écartée**, y compris comme repli. |
| Moteur C++23 écrit pour WebFront | Maîtrise totale du bac à sable. | Un interpréteur à écrire, à durcir et à maintenir : un projet à lui seul, sans l'audit d'un moteur de navigateur. | **Écartée**, y compris comme repli. |
| Conteneur ou service distant d'exécution | Isolement par le système. | Un service, une image, un réseau, des secrets : l'inverse d'un MCP loopback d'un produit autonome (ADR-025, 030). | **Écartée.** |
| **Un Worker dans un iframe isolé d'une vue web de l'application** | Le moteur web est déjà là et durci ; une origine opaque et une politique de contenu propres ; terminaison à l'échéance ; même principe que le reste de WebFront. | Dépend d'une vue ; la garantie dépend de chaque moteur (#951) ; la mémoire du script n'est pas bornée. | **Retenue.** |

## Décision

### 1. Un exécuteur facultatif, inactif sans activation

L'exécuteur est un **composant facultatif** ([ADR-010](ADR-010-composants-et-outils-optionnels.md)) sous
`include/webfront/mcp/`, que l'application active explicitement. Son JavaScript n'est **pas** dans les ressources du
cœur : l'[ADR-016](ADR-016-bootstrap-comme-socle.md) et le test `MinimalCoreAssets` ne changent pas. Sans activation, rien
n'est publié ni lié, aucune route n'est servie et le catalogue des clients ne change pas.

### 2. Le moteur est une vue web

Le script s'exécute dans un **Worker**, lui-même dans un **iframe `sandbox="allow-scripts"`** (origine opaque), dans une
**vue web de l'application**, visible ou cachée. Aucun autre moteur n'est envisagé ni embarqué, y compris comme repli : sans
vue possible, l'exécution est **refusée** avec une raison lisible par le modèle (code `webfront.code.noview`).

Un iframe et un Worker **neufs** par exécution ; ils sont détruits à la fin, à l'échéance ou à l'annulation. Un document
dédié, servi avec sa propre `Content-Security-Policy` (celle par défaut de l'ADR-008 n'autorise pas un Worker `blob:`),
porte l'iframe ; la page de la vue n'en partage aucune ressource.

### 3. La page relaie, le C++ décide

Le bac à sable **n'ouvre jamais le pont** (ADR-008) : il parle seulement par `postMessage` à la page qui l'héberge, et la
page relaie chaque appel d'outil à l'application. La page ne décide de rien : le C++ applique à chaque appel du script les
**règles d'un appel direct**, par le même chemin que `performCall` :

- l'audience : un outil `.app` seul reste un outil inconnu pour le script ;
- la coupure des écritures, évaluée à chaque appel (une écriture refusée au milieu d'un script ne coupe pas les lectures
  suivantes) ;
- `mcp::Call` et le rapport à `onCall`, chaque appel imbriqué étant relié à son exécution dans `CallReport` ;
- l'annulation : l'annulation de l'exécution, son échéance, la fin de session, la fermeture du service et la perte de la
  vue arrêtent l'exécution et ses appels en cours ; une réponse tardive est écartée.

L'exécution est possédée et jointe par l'application (ADR-006) ; l'arrêt de l'application la joint avant la destruction de
ses dépendances. Les appels d'un script n'empêchent pas les autres sessions d'être servies.

### 4. Le choix de la vue est fait par le C++

Le C++ choisit la vue **à partir de la preuve de vue** (ADR-031), jamais sur déclaration de la page :

1. la fenêtre visible, si l'application en a une et que sa vue est prouvée ;
2. sinon une **vue cachée**, ouverte par l'application sans rien afficher ni prendre le focus, sur les frontends qui en ont
   un mode (WKWebView, WebView2) ; WebKitGTK et CEF n'ont pas de mode caché : il est fourni (#949) ou son refus est
   consigné ;
3. sinon l'appel échoue tout de suite (`webfront.code.noview`).

**Une page ouverte dans le navigateur du système n'exécute pas de script.** Elle n'a pas de preuve de vue : ce qu'elle
déclare n'est pas une identité, et un résultat de script qu'elle renverrait au modèle serait un résultat qu'une page
quelconque aurait pu fabriquer. Seule une vue prouvée par l'application, ou une vue cachée que l'application a ouverte
elle-même, exécute. Les échéances sont appliquées **côté C++**, sans dépendre des minuteries de la page (celles d'une vue
cachée sont ralenties). Une vue qui se ferme, se recharge ou se reconnecte pendant une exécution termine l'appel ; le
script n'est jamais relancé ailleurs.

### 5. Deux outils : `code_read` et `code_run`

Un client autorise un outil une fois pour toutes ; avec un seul outil d'exécution, la personne ne distinguerait plus lire
et modifier. D'où deux outils (#950) :

- `code_read` : seuls les outils `.readOnly` y sont appelables ; annoncé avec `readOnlyHint: true`. Un outil
  `writesConditionally` n'y est jamais appelable ;
- `code_run` : tous les outils du modèle, soumis à la coupure des écritures à chaque appel.

La découverte se fait en deux temps : une liste courte des outils, puis les **déclarations TypeScript** à la demande
(#945). L'auteur peut réserver un outil à l'appel direct. Le catalogue d'une session est choisi **par client** : un client
qui a son propre mode code garde le catalogue direct ; les deux catalogues ne sont jamais servis en entier. Les noms
`code_read` et `code_run` sont réservés sans casser une application qui les utiliserait déjà (elle les garde tant qu'elle
n'active pas l'exécuteur).

### 6. Limites

Chaque exécution a des bornes fixées par l'application, avec des défauts : taille du script, durée totale, nombre d'appels,
appels simultanés, taille du résultat et taille du journal du script. Le dépassement d'une borne termine l'exécution avec le
code `webfront.code.limit` et un message qui dit laquelle ; le journal, lui, est coupé et l'issue le dit. Les autres causes
de fin gardent le code qui les dit : `webfront.timeout` (l'échéance), `webfront.cancelled` (annulation, fin de session,
fermeture du service), `webfront.code.script` (le script a levé une exception ou n'a pas pu démarrer),
`webfront.code.noview` (aucune vue, section 4) et `webfront.code.viewlost` (la vue a disparu en cours d'exécution). Un appel
d'outil refusé ou en erreur arrive au script avec son propre code (`webfront.denied` pour une écriture coupée,
`webfront.notFound` pour un outil inconnu ou réservé à une vue) et le script peut le rattraper. Un résultat que le script ne
peut pas sérialiser est rapporté comme tel, jamais tronqué en silence (#948).

**Le moteur et l'exécution (#947).** Le C++ ne connaît le moteur que par deux interfaces : `Engine` (démarrer un script,
l'arrêter) et `Channel` (ce que le moteur demande et rapporte : un appel d'outil, une ligne de journal, la valeur rendue,
une défaillance). Une `Execution` possède le script, ses appels, ses bornes et sa fin ; elle **rapporte une seule fois**, sur
le fil qui l'a terminée, et toute fin arrête le moteur et abandonne les appels en cours, dont la réponse tardive est écartée.
Chaque appel du script suit `performCall` : même audience, même coupure des écritures, même `mcp::Call` (qui porte le numéro
de l'exécution) et même rapport à `onCall`, où `CallReport::execution` le relie à son exécution et `nested` le distingue
d'un appel de client. L'échéance est appliquée par l'appelant qui attend l'exécution (`Reply::later`) : elle ne dépend
d'aucune minuterie de la page. La fermeture du service arrête les exécutions et attend, pour une durée bornée, qu'elles aient
rapporté leur fin avant de rendre la main : l'application joint ses exécutions avant de détruire ses dépendances.

**Le bac à sable dans la page (#948).** `mcp/CodeView.hpp` réalise le moteur. Un relais par application sert le document
`/webfront/code/sandbox.html` avec sa `Content-Security-Policy` (`default-src 'none'`, un `script-src` à nonce frais à chaque
réponse, `'unsafe-eval'` pour le seul Worker, `worker-src blob:`, `connect-src 'none'`, `sandbox allow-scripts`) et enregistre trois fonctions du pont que seule
la page appelle : `webfront.code.call`, `.log` et `.done`. Les scripts de la page (`scripts::runner`), du document
(`scripts::sandbox`) et du Worker (`scripts::workerMain`) sont des littéraux de cet en-tête : une application qui ne
l'inclut pas ne les sert pas, et les ressources du cœur (ADR-016) ne changent pas. La page injecte son script avec
`UI::addScript` au démarrage d'une exécution ; elle crée un `<iframe sandbox="allow-scripts">` neuf, invisible mais mis en page (un pixel transparent : un cadre
`hidden` est seul dans un processus que Chromium met à la priorité la plus basse sous Windows, #1115), n'accepte un
message que de la fenêtre de ce cadre et que s'il porte la clé de l'exécution, borne ce qu'elle relaie et supprime le cadre
à la fin, ce qui termine son Worker. Le texte du script n'entre jamais dans le source du Worker : il lui est envoyé une fois ses protections en place et compilé comme corps d'une fonction asynchrone, si bien qu'un script qui ferme son enveloppe ne s'exécute qu'après elles. Ce que la page relaie au-delà de sa borne est refusé (`webfront.code.limit`), jamais coupé, sauf une ligne de journal, coupée avec sa marque. Le script reçoit `tools` (une fonction asynchrone par outil, qui rejette avec une
`ToolError` portant le `code`) et `console` (un journal borné). Le script est le corps d'une fonction `async` : `return`
et `await` y sont permis, et son résultat est `JSON.stringify` ; un résultat qui n'est pas sérialisable (référence
circulaire, `BigInt`) termine l'exécution avec `webfront.code.script` et le message qui le dit, un résultat absent vaut
`null`, et les arguments d'un appel qui ne sont pas du JSON rejettent cet appel avec `webfront.malformed`.

La page ne décide de rien : le C++ ne sert un appel que s'il vient du `UI` pour lequel le moteur a été créé. Le relais
retire aussi du Worker les globales que la politique refuse (`fetch`, `WebSocket`, `indexedDB`, `Worker`…) : c'est une
seconde ligne, jamais la première, et les essais la désactivent (`ViewRelay::hardenGlobals(false)`) pour montrer que la
politique seule refuse le réseau, avec pour témoin que la page atteint le serveur par les mêmes requêtes.

**Premiers constats (2026-12-16).** Sous WebKitGTK et sous CEF, la politique seule refuse `fetch`, `XMLHttpRequest`,
`WebSocket`, `EventSource`, `importScripts` et `indexedDB`, et la page atteint le serveur par les mêmes requêtes (le témoin).
Elle ne couvre pas `CacheStorage` : `caches.open` réussit dans l'origine opaque sous WebKitGTK, et échoue sous CEF. Le
durcissement des globales le retire, et la matrice des moteurs (#951) dit ce que chacun fait.

**Essais et écarts (2026-12-16).** La [matrice des moteurs](../PROJECT_STATUS.md#scripts-of-an-agent-isolation-by-engine)
donne les refus de WebKitGTK, CEF, WKWebView et WebView2, et le
[rejeu du protocole](../CODE_MODE_BASELINE.md#results) les mesures, sans modèle puis avec Claude Code 2.1.348
(`claude-sonnet-5-5`, sans mode code) et Codex CLI 0.177.4 (`gpt-6.1-terra`, avec le sien), cinq fois par tâche et par
mode, les 100 réponses exactes.

- Le gain attendu est là pour un client sans mode code quand les résultats sont volumineux : la recherche dans le journal
  passe de 1 025 230 à 12 078 tokens d'entrée (médianes), les étapes dépendantes de 44 105 à 11 876.
- La perte attendue n'est pas celle annoncée : la tâche courte ne coûte pas plus de tokens ; la boucle de 11 mesures, que
  Claude Code appelle en parallèle, en coûte 17 695 au lieu de 16 187.
- **Un client qui a son mode code ne gagne rien à l'exécuteur** (Codex : 46 810 à 46 932 tokens avec lui, 37 157 à 37 472
  avec le sien, sauf la boucle) : le guide recommande de ne pas le lui offrir (`Options::clients`).

Écarts avec la décision :

1. `CacheStorage` n'est pas refusé par la seule politique sous WebKitGTK ni sous WKWebView ; le retrait des globales du
   Worker, seconde ligne, le couvre, et l'origine opaque est neuve à chaque exécution.
2. WebKitGTK et CEF n'ont pas de vue cachée : une application sans fenêtre y refuse le script (`webfront.code.noview`), ce
   que la section 4 prévoyait.
3. La page relais borne ses appels en cours, si bien qu'un script qui en lance trop à la fois peut finir en erreur d'outil
   plutôt qu'en `webfront.code.limit`, selon le moteur ; les deux l'arrêtent. Dans la fenêtre cachée de WebView2, la page a
   mis jusqu'à 3 s à répondre sous une inondation.
4. **La mémoire du script n'est pas bornée** (limite acceptée). Avec une allocation sans fin, mesurée le 2026-12-16 :

   | Moteur | Conditions | Résultat |
   | --- | --- | --- |
   | CEF | Linux, mémoire plafonnée à 3 Gio | L'exécution finit à son échéance, le script suivant s'exécute ; des processus de CEF signalent `stack smashing detected`. Pas d'essai sans plafond. |
   | WKWebView | CI macOS, fenêtre visible puis cachée | La fenêtre est perdue (processus web tué ou en faute après 24 à 30 s, `webfront.code.viewlost`). |
   | WebKitGTK | Linux, plafond de 3 Gio | La fenêtre est perdue (`webfront.code.viewlost` après 2 s). |
   | WebKitGTK | CI Linux, sans plafond | WebKit tue le processus à 11 Go, l'exécution finit à son échéance, le script suivant n'est pas atteint. |
   | WebView2 | CI Windows | L'exécution finit à son échéance, le script suivant n'est pas atteint dans les 180 s du test. |

   Seul CEF, sous un plafond, a laissé l'application utilisable. [#994](https://github.com/BareNative/WebFront/issues/994) porte la détection de la perte, la
   reprise de la vue et un essai par moteur.

**Adoption (2026-12-16).** Essayée sur une copie jetable d'une application consommatrice (SiliconForge, 23 outils), sans
rien publier dans son dépôt. Elle a changé deux fichiers : inclure `mcp/CodeTools.hpp`, appeler `enable` avant `serve` et
`attach` après, passer `offerTool`, et **garder la poignée `CodeTools` aussi longtemps que le service** (les outils ne la
tiennent que faiblement). Elle a hérité sans rien changer de l'écouteur et du jeton, de la preuve de vue et de la vue qui
exécute, de la politique de contenu, des codes d'erreur de ses outils, du refus des écritures à `code_read` et des bornes par
défaut. Restent à sa charge : la durée par défaut (20 s) arrête ses mesures longues, qu'elle borne à 10 minutes ; 9 de ses
outils de lecture n'annoncent pas de schéma de sortie et sont déclarés `Promise<unknown>`. La journalisation des appels
imbriqués dans sa fenêtre et sa coupure des écritures n'ont pas été essayées dans la copie.

## Modèle de menace

Le script est écrit par un modèle, donc **indirectement par tout texte que le modèle a lu** : traitez-le comme du code non
fiable qui agit avec les droits du jeton MCP, pas davantage.

| Menace et gravité | Mesures | Risque résiduel |
| --- | --- | --- |
| Le script sort du cadre : réseau, stockage, document de la page, pont — élevée | Iframe `sandbox="allow-scripts"` (origine opaque), CSP dédiée, Worker neuf, aucun accès au pont, relais par la page qui vérifie la source des messages ; refus rejoués sur chaque moteur avec un témoin positif (#951). | Dépend de chaque moteur : un moteur qui échoue à un refus n'est pas annoncé comme pris en charge. Une faille du moteur web n'est pas du ressort de WebFront. |
| Le script appelle ce que l'agent ne pourrait pas appeler — élevée | Le C++ applique audience, coupure des écritures et `mcp::Call` à chaque appel ; `code_read` n'appelle que `.readOnly`. | Un script d'écriture admis écrit autant que l'agent le pourrait directement ; la coupure s'applique appel par appel. |
| Boucle infinie ou appels en rafale — moyenne | Échéance C++, bornes d'appels et de simultanéité, Worker détruit. | Les appels admis avant l'échéance vont à leur terme s'ils ont commencé. |
| **Mémoire du script — moyenne** | Aucune : **rien ne la borne** dans une vue web. Une allocation sans fin est observée sur chaque moteur (#951). | Elle peut ralentir ou tuer la vue ; l'application doit rester utilisable et l'exécution suivante réussir. À défaut, cela est consigné comme limite, pas masqué. Constaté (version 1.6) : voir « Essais et écarts » ; reprise suivie par #994. |
| Un résultat d'outil injecte des consignes — élevée | Un résultat d'outil est une **donnée** : le script peut la transmettre au modèle comme tout autre appel ; documenté. | Le script ne rend pas le texte moins dangereux, il le déplace. |
| Une page sans preuve fabrique un résultat — élevée | Seule une vue prouvée ou cachée par l'application exécute (section 4). | Une vue compromise par une dépendance embarquée parle au modèle (déjà dans l'ADR-030). |
| Messages forgés ou en inondation entre cadre et page — moyenne | Source vérifiée, échange lié à son exécution, messages tardifs écartés, volume borné : le cadre arrête le Worker qui poste plus de 40 000 messages et termine par `webfront.code.limit`, pour qu'aucune file ne survive à l'exécution (#1067). | À qualifier sur chaque moteur (#951). |

## Liens avec les ADR existants

| ADR | Ce qui change | Ce qui ne change pas |
| --- | --- | --- |
| [003](ADR-003-protocole-binaire-et-bornes.md) | Rien : aucune modification du format de fil n'est attendue. Si une story en demandait une, elle amenderait l'ADR-003 et ferait évoluer les deux codecs ensemble. | Codec, types et bornes du pont. |
| [006](ADR-006-taches-structurees-et-arret.md) | Une exécution et ses appels imbriqués sont une tâche de plus, possédée et jointe. | Possession, annulation et jointure de chaque tâche. |
| [008](ADR-008-contenu-de-confiance-et-origines.md) | Un document servi avec sa propre CSP pour le bac à sable. | Le bac à sable n'ouvre jamais le pont ; la CSP par défaut des pages ; aucune promesse de bac à sable pour du code tiers au-delà des essais de #951. |
| [010](ADR-010-composants-et-outils-optionnels.md) | Un composant de plus, facultatif. | Les composants n'entrent pas dans le cœur. |
| [016](ADR-016-bootstrap-comme-socle.md) | Rien. | Liste fermée des ressources du cœur et budget : `MinimalCoreAssets` passe sans changement. |
| [030](ADR-030-mcp-de-l-application-et-mcp-apps.md) | Deux outils réservés, un catalogue pour le code choisi par client, des déclarations TypeScript et des schémas de sortie signalés. L'extension du contrat de valeurs (#946) amende la section 3. | Écouteur, jeton, admission, `onCall`, coupure des écritures, vues MCP Apps. |

## Migration

1. L'ADR et la mesure de référence (#943, #944).
2. Le catalogue typé, livrable seul (#945), et l'extension du contrat de valeurs, qui peut avancer à part (#946).
3. L'exécuteur C++ testable sans navigateur (#947), le bac à sable (#948) et le choix de la vue (#949).
4. Les outils MCP (#950).
5. La qualification sur chaque moteur (#951), puis l'exemple, le guide, la mesure finale et l'acceptation (#952).

## Critères d'acceptation complémentaires

- Un script appelle plusieurs outils, en série et en parallèle, et rend un seul résultat au modèle, fenêtre visible puis cachée.
- Chaque appel du script suit les règles d'un appel direct : audience, coupure des écritures, journal, annulation.
- Le script n'atteint ni le réseau, ni le stockage, ni le pont, ni le document de la page, sur chaque moteur annoncé.
- Une boucle infinie ou une vue perdue termine l'appel dans son délai, et l'application reste utilisable. **Exception
  (version 1.6)** : une allocation sans fin, que rien ne borne, peut perdre ou bloquer le processus web de la vue et, avec
  lui, la fenêtre ; c'est une limite consignée, non une garantie ([#994](https://github.com/BareNative/WebFront/issues/994)).
- Sans activation, rien n'est publié ni lié ; `MinimalCoreAssets` passe sans changement.
- Les gains et les pertes sont mesurés contre l'appel direct et contre le mode code des clients, et publiés avec client,
  modèle et date.

## Conséquences

Une application peut laisser un agent faire en un appel ce qui en coûtait trente, sans réécrire ses outils, avec le contrôle
d'accès de l'appel direct et sans autre moteur que celui qu'elle embarque déjà. Le coût porte sur une vue de plus à
fiabiliser (visible ou cachée, selon le frontend), sur un isolement qui vaut ce que vaut chaque moteur et qu'il faut
qualifier et dater, sur une mémoire que rien ne borne, et sur des tâches courtes où le mode code coûte plus cher que
l'appel direct (publiées comme les autres, #944 et #952). Une application sans vue possible ne reçoit pas de repli : elle
garde l'appel direct.

## Références

- [ADR-003](ADR-003-protocole-binaire-et-bornes.md), [ADR-006](ADR-006-taches-structurees-et-arret.md),
  [ADR-008](ADR-008-contenu-de-confiance-et-origines.md), [ADR-010](ADR-010-composants-et-outils-optionnels.md),
  [ADR-016](ADR-016-bootstrap-comme-socle.md), [ADR-030](ADR-030-mcp-de-l-application-et-mcp-apps.md),
  [ADR-031](ADR-031-surface-de-rendu-natif.md), [APPLICATION_MCP](../APPLICATION_MCP.md).
- Anthropic, [Programmatic Tool Calling](https://platform.claude.com/docs/en/agents-and-tools/tool-use/programmatic-tool-calling).
- [CODE_MODE_BASELINE](../CODE_MODE_BASELINE.md) : le protocole de mesure de l'appel direct et du mode code des clients (#944).
- Épique #942 et stories #943 à #952.
