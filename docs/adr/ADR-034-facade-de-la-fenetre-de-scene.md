# ADR-034 : Ouvrir la fenêtre d'une scène native et présenter une image finale sans code propre au système

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-24 | Proposée | Ambroise Leclerc | Façade commune de la fenêtre de scène et présentateurs Vulkan et Metal au-dessus des adaptateurs de l'ADR-031 (#1192). | Branche `1192-scene-window-adr` |
| 1.1 | 2026-12-24 | Proposée | Ambroise Leclerc | Section 4 précisée par le code : tampons, octets jamais convertis, bail gardé entre deux images, extensions dites par périphérique. | Branche `1192-vulkan-presenter` |
| 1.2 | 2026-12-27 | Proposée | Ambroise Leclerc | La fenêtre commune tient aussi les régions de la page (`scene::Regions`), son exécuteur diffère un travail (`scheduleAfter`) et `runUntilClosed()` accepte un `std::stop_token` (#1244) : une application n'appelle plus l'API d'un système pour cela. Le signal reste à l'application, qui le reçoit et demande l'arrêt. | Branche `1244-scene-window-loop` |

## État et chronologie

**Proposée** le **2026-12-24** (issue #1192), avant le code. Elle sera acceptée quand un même exemple, sans `#ifdef` de
système dans son code de fenêtre et de présentation, aura été construit et lancé sous Windows, Linux et macOS.

## Contexte

L'[ADR-031](ADR-031-surface-de-rendu-natif.md) donne un contrat commun à la surface : session, générations, emprunts,
capacités négociées. Ses trois adaptateurs de bureau (`win32surface`, `gtksurface`, `cocoasurface`) le respectent, mais
chacun a sa fenêtre, ses options et sa séquence de démarrage. L'application qui porte sa scène d'un système à l'autre
réécrit donc :

- l'ouverture : l'ordre de `holdSurface`, `show`, `validateImport`, `qualifyOverlay` et de l'attachement, avec les
  attentes que chaque toolkit demande, ne se lit que dans `examples/native-rendering/` ;
- la demande de capacités : `nativeTarget` sous Windows et macOS, `imageImport` ou `cpuImageCopy` sous Linux ;
- la présentation : une swapchain sur un `HWND`, des images DMA-BUF ou une copie sur un `ImageSink`, un `CAMetalLayer`.
  C'est l'essentiel du coût, environ 250 lignes de Vulkan pour Linux ;
- les services de la fenêtre (plein écran, titre, thème, fond, capture), présents d'un côté et absents de l'autre.

L'ADR-031 écarte que WebFront crée le périphérique, la swapchain ou un thread de rendu : cela imposerait une API et une
cadence à un moteur qui a les siennes. Cette raison vaut pour le contrat. Elle ne vaut pas pour un composant facultatif
que l'application choisit et auquel elle prête son propre périphérique.

## Décision

### 1. Deux composants facultatifs au-dessus des adaptateurs

| Composant | En-tête | Rôle | Dépend de |
| --- | --- | --- | --- |
| Fenêtre de scène | `frontend/SceneWindow.hpp` | ouvrir la fenêtre du système et y attacher une session, en un appel | l'adaptateur de la cible, aucun SDK graphique |
| Présentateur Vulkan | `components/graphics/VulkanPresenter.hpp` | présenter l'image finale d'un moteur Vulkan | les en-têtes de Vulkan, jamais sa bibliothèque |
| Présentateur Metal | `components/graphics/MetalPresenter.hpp` | présenter la texture finale d'un moteur Metal | le runtime Objective-C |

Aucun n'est inclus par `WebFront.hpp`, `Bridge.hpp` ni un frontend. La fenêtre et le présentateur s'ignorent : la première
sert un moteur qui présente lui-même, le second sert un hôte qui a son propre conteneur. Ils se rencontrent sur des types
neutres de l'ADR-031 (`Lease`, `ImageSink`) et sur la sonde d'import de la section 4.

Les adaptateurs restent l'API de bas niveau. `Window::native()` rend celui de la cible : ce que la façade n'offre pas
n'oblige pas à l'abandonner. La façade n'accède qu'à leur partie publique ; elle n'ajoute aucun état à la session.

### 2. Ce qui est commun, négocié, refusé

| | Exemples | Règle |
| --- | --- | --- |
| **Commun** | titre, taille, thème, couleur de fond, plein écran, boucle, fermeture, politique de contenu | même nom et même effet sur les trois systèmes. Une option qui n'a pas d'effet quelque part n'est pas commune : elle reste dans l'adaptateur |
| **Négocié** | disposition (panneau, superposition), copie par le CPU, routage par régions | l'application demande et liste ses replis ; la configuration obtenue et ce qui a été refusé en route sont lisibles |
| **Refusé** | superposition non prouvée, aucune image importable et copie non autorisée, moteur web absent | l'ouverture échoue avec l'étape et la raison de l'adaptateur, sans fenêtre laissée derrière elle |

La façade choisit la **présentation** à la place de l'application, contrairement à la section 4 de l'ADR-031 : elle demande
celle que la fenêtre de la cible offre sans copie par le CPU (`nativeTarget`, ou `imageImport`). Ce choix ne dégrade rien et
n'a qu'une réponse par système. Tout ce qui dégrade reste une demande explicite :

- `panelFallback` : le panneau quand la superposition est refusée. La fenêtre est alors refaite, sa disposition étant fixée à
  sa création ;
- `cpuCopyFallback` : `cpuImageCopy` quand aucun import n'est validé.

Le défaut de la disposition est le **panneau**, seul offert sur les trois systèmes : le défaut n'a donc jamais besoin d'un
repli. La superposition est refusée sous macOS avec la seule API publique (NATIVE_RENDERING_MACOS_OVERLAY).

### 3. Ouverture en un appel

`open()` s'appelle sur le thread d'interface et rend une fenêtre attachée, ou un échec. Elle enchaîne :

1. création de la fenêtre, surface retenue (`holdSurface`) ;
2. affichage, puis attente que le toolkit ait son renderer ;
3. validation de l'import avec la sonde de l'application, si la cible présente des images ;
4. qualification de la superposition, si elle est demandée ;
5. repli permis et nécessaire : fermeture, puis reprise en 1 avec le panneau ;
6. surface libérée, attachement avec la demande que 3 et 4 permettent.

Elle sert la boucle de la fenêtre pendant ses attentes, toutes bornées. Une application hébergée dans une boucle étrangère
utilise l'adaptateur et `attachDesktop()`.

L'algorithme est écrit une fois, sur une description de la plateforme. Il se vérifie donc sans toolkit, ordre et replis
compris, et les trois descriptions ne contiennent aucune décision.

La page vient d'un serveur que l'application a démarré avec `frontend::ServerOnlyFrontend`, un frontend qui n'ouvre rien.
La façade ne reçoit que l'URL et les preuves de vue : elle ne dépend pas du serveur (ADR-031, section 1).

### 4. Présentateur : l'application garde son périphérique

Le moteur crée son instance, son périphérique et sa file, et les **prête** au présentateur. Le présentateur possède ce qui
relie une image finale à l'écran : swapchain, anneau d'images exportées, tampon de copie, clôtures.

- **Une opération.** `present(bail, image, fini)` prend le bail et copie l'image du moteur vers la cible. `fini` dit au moteur
  que son image est réutilisable. La source est une image, ou un tampon qu'un shader a écrit.
- **Le bail rentre de lui-même.** Une fenêtre reste empruntée tant que sa swapchain vit, y compris entre deux images : rendre le
  bail à chaque image obligerait à attendre que la file soit vide, donc à arrêter le moteur. Le présentateur le rend dès que
  l'hôte reprend la surface, après avoir détruit la swapchain. Un `imageSink` est rendu à la fin de chaque image.
- **Les octets ne sont jamais convertis.** 8 bits par canal, dans l'ordre que le moteur annonce ; le résultat est le même que le
  format soit UNORM ou SRGB.
- **L'image est copiée**, de GPU à GPU. Prêter au moteur l'image de la swapchain éviterait cette copie, mais lui imposerait
  le format, l'usage, l'ordre d'acquisition et le modifier de la cible, c'est-à-dire ce que le présentateur doit cacher. Un
  moteur qui veut cette copie en moins emprunte la surface et présente lui-même.
- **La cible vient du bail** : `win32Window` donne une swapchain, `imageSink` des DMA-BUF au format que l'hôte a validé, ou la
  copie par le CPU quand la session l'a négociée. Le présentateur ne change jamais de voie de lui-même.
- **La file est partagée.** `vkQueueSubmit` exige un accès exclusif : le moteur donne le verrou de sa file, ou prête une file que
  personne d'autre n'utilise. Le présentateur n'attend jamais le périphérique entier, dont les autres files ne sont pas à lui.
- **Les extensions sont dites avant la création** du périphérique (`instanceExtensions()`,
  `deviceExtensions()`), puisque le moteur le crée. La seconde ne rend que celles que le périphérique possède : un périphérique
  sans export peut encore servir la copie par le CPU.
- **La sonde d'import** (`graphics::ImportProbe`) est fournie par le présentateur et donnée à `open()`. L'application n'y
  voit ni fourcc ni modifier.

Le présentateur Metal suit les mêmes règles, avec trois différences qui viennent du système : il ne demande qu'une file de
commandes ; la couche prend le périphérique, le format et la taille des images du moteur, et le compositeur les met à l'échelle ;
le bail rentre à la fin de chaque image, parce que Metal garde lui-même la couche tant qu'une image est en route.

Les types Vulkan passent par des identifiants opaques dans l'interface neutre. Seul `VulkanPresenter.hpp` inclut les en-têtes
de Vulkan, et toutes ses fonctions viennent du `vkGetInstanceProcAddr` du moteur : rien n'est lié.

### 5. Threads

| Thread | Ce qui s'y exécute |
| --- | --- |
| Interface | `open()`, les services de la fenêtre, la boucle, la fermeture |
| Moteur | `present()`, depuis un seul thread à la fois |
| Présentateur | un thread qui attend les clôtures, remet les images à l'hôte et rend les baux ; il n'a pas de cadence |

Sous Windows, le thread qui présente doit voir les pixels réels : le présentateur l'assure pour ses appels, et
`scene::EngineThread` le fait pour un moteur qui mesure lui-même la fenêtre. Ailleurs il est vide.

### 6. Fermeture

`Window::shutdown(délai)` ferme la fenêtre, laisse la session se détacher et attend, dans la limite donnée, que les baux
reviennent. Le moteur arrête avant de soumettre, et le présentateur vit au moins jusqu'à la fin de cette attente.

### 7. CMake

`webfront_use_native_rendering(<cible>)` prend le moteur web du système, comme `webfront_use_native_window()`, ajoute ce que
le rendu natif demande, et dit quoi installer quand quelque chose manque : la configuration s'arrête, sauf avec `OPTIONAL`, qui
laisse la cible intacte. Une fenêtre de scène n'a pas de repli dans le navigateur, contrairement à une page. Elle ne choisit ni ne propose **jamais** CEF : une
texture de l'interface composée par le moteur est un autre besoin (section 11 de l'ADR-031), que l'application active
elle-même.

## Options écartées et motifs

- **Fondre les trois adaptateurs en une classe** : leurs différences sont celles des systèmes ; les cacher priverait les
  applications qui en ont besoin, et les tests de chaque adaptateur de leur objet.
- **Une hiérarchie virtuelle de fenêtres** : une seule plateforme existe par binaire ; le choix est fait à la compilation.
- **Un repli automatique**, même journalisé : l'ADR-031 le refuse, et une copie par le CPU découverte en production coûte
  plus qu'un refus au premier lancement.
- **Un périphérique Vulkan créé par WebFront** : un moteur a déjà le sien, avec ses extensions et ses allocations.
- **MoltenVK sous macOS** : ajouterait une dépendance pour présenter une image que Metal présente directement.
- **Un présentateur qui choisit le thread et la cadence** : c'est la politique du moteur.

## Conséquences

- **Bénéfice :** une application écrite pour un système se porte sans code de fenêtre ni d'export d'images. Entre Vulkan et
  Metal, le moteur reste à porter.
- **Coût accepté :** une copie de GPU à GPU par image, et une interface de plus à garder compatible.
- **Coût accepté :** une option commune doit exister dans les trois adaptateurs avant d'entrer dans la façade.
- **Risque :** les preuves de l'ouverture prennent jusqu'à quelques secondes (superposition) ; `profileFolder` évite de les
  refaire sous Windows.

## Vérification attendue

1. L'algorithme d'ouverture sur une plateforme simulée : ordre des étapes, chaque refus, chaque repli permis et non permis,
   aucune fenêtre laissée après un échec.
2. `adapterConformance` à travers la fenêtre de la façade, sur chaque système.
3. Chaque présentateur : pixels relus après présentation, redimensionnement, perte de la surface pendant une image, retour
   de tous les baux.
4. Le même exemple construit et lancé en CI sous Windows, Linux et macOS.

## Sources

Issues #1192, #900, #1169 à #1173. Guides : [NATIVE_RENDERING](../NATIVE_RENDERING.md),
[NATIVE_RENDERING_MATRIX](../NATIVE_RENDERING_MATRIX.md). Décisions liées : ADR-007 (frontends), ADR-010 (composants),
ADR-017 (transport), ADR-031 (surface).
