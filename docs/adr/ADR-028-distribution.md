# ADR-028 : Distribuer une application sans imposer d'outil, de clé ni de serveur

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-05 | Proposée | Ambroise Leclerc | Périmètre de la distribution : paquets, empaquetage, SBOM et mise à jour ; première livraison, le SBOM (#762). | Branche `762-distribution` |

## État et chronologie

**Proposée.** Décision initiale : **2026-12-05** (version 1.0).

## Contexte

WebFront se consomme par `add_subdirectory` ; l'installeur, la signature et la mise à jour d'une application sont à sa
charge. Une application soumise à des exigences de traçabilité doit pourtant énumérer ce qu'elle embarque, dont des
dépendances C++ épinglées par WebFront et des paquets npm que seul le verrou connaît.

## Décision

La distribution se découpe en trois lots indépendants, livrés séparément :

1. **Paquets.** Les ports vcpkg et Conan viennent après `install()` et `find_package(WebFront)` (#498) ; ils épinglent
   stdnet et stdexec aux mêmes révisions que la construction directe.
2. **Empaquetage.** Des aides CPack facultatives ; aucune n'impose un format ni ne signe avec une clé de WebFront. Le
   SBOM SPDX est la première aide : `webfront_write_sbom()`, en CMake seul.
3. **Mise à jour.** Un composant facultatif hors du cœur (ADR-010), qui vérifie la signature avec la clé de
   l'application avant un remplacement atomique, avec retour arrière. WebFront n'héberge aucun serveur et ne fournit
   aucune clé.

## Options écartées et motifs

- Générer le SBOM par un outil tiers : il ne connaît ni les révisions récupérées par CMake ni le verrou `wf`.
- Un outil d'empaquetage propre à WebFront : CPack et les outils de chaque plateforme existent.

## Conséquences

- **Bénéfice :** la liste des dépendances connues de la construction est produite par la construction.
- **Limite :** le SBOM n'énumère ni les bibliothèques système ni le moteur web, et ne déclare pas de licences ; les
  paquets du verrou sont une borne supérieure du JavaScript livré.
- **Reste à faire :** ports, installeurs et mise à jour vérifiée.

## Prescriptions d'implémentation et de génération de code

- Que les révisions inscrites soient lues dans les sources qu'utilise la construction, jamais supposées d'après
  l'épinglage ; qu'une révision inconnue soit dite `NOASSERTION`.
- Qu'aucune documentation ne présente le SBOM comme une conformité.

## Sources et vérification

- [Guide](../DISTRIBUTION.md), [WebFrontSbom](../../cmake/WebFrontSbom.cmake), test
  [CheckSbom](../../test/cmake/CheckSbom.cmake).
