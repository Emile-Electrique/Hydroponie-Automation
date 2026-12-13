# Machine V1 (prototype 1)

<p align="center">
  <img src="../10_journal/photos/2026/PXL_20260621_202005503.jpg" alt="La machine V1 en fonctionnement" width="40%">
  &nbsp;
  <img src="../10_journal/photos/2026/PXL_20260508_174301336.jpg" alt="Intérieur de la machine V1" width="54%">
</p>

**État : construite et documentée, remplacée par la [V2](../machine_v2/README.md) comme version principale.** Ces documents restent modifiables : on peut les corriger, les compléter et s'en servir comme base.

## Bilan

| | |
|---|---|
| **Période** | Construction de mars à mai 2026, première culture en juin 2026 |
| **Phases atteintes** | 0 (concept) et 1 (prototype) terminées. Phase 2 (instrumentation fiable) arrêtée |
| **Raison de l'arrêt** | Les instruments de mesure se sont révélés **non fiables** |
| **Suite** | Nouveaux instruments commandés pour la V2 |

> **À compléter (PO-19)** : quels instruments posaient problème, avec quels symptômes et quelles mesures à l'appui ? Cette information évitera de refaire les mêmes choix.

## Contenu

| Section | Contenu |
|---|---|
| [01 Cahier des charges](01_cahier_des_charges/README.md) | Exigences d'origine |
| [02 Architecture](02_architecture/README.md) | Diagramme de blocs, [entrées, sorties et interfaces](02_architecture/interfaces.md) |
| [03 Électrique](03_electrique/README.md) | [Carte de contrôle rév. A](03_electrique/carte_de_controle/README.md), schémas de branchement |
| [04 Mécanique](04_mecanique/README.md) | Boîtier en bois, modèles 3D, hydraulique |
| [05 Logiciel](05_logiciel/README.md) | Fonctions et structure (code pas encore versionné) |
| [06 Nomenclature](06_nomenclature/README.md) | Pièces de la machine et de la carte |
| [07 Essais](07_essais/README.md) | Plan d'essais, procédures d'étalonnage |
| [Assemblage](assemblage.md) | Procédure d'assemblage reconstituée |

L'histoire en photos est dans la [rétrospective du prototype 1](../10_journal/2026/2026-06-21_retrospective-prototype-1.md).

## Avant de modifier ou de remettre en service la V1
Les incohérences connues (broches des pompes, affectation des relais, résistance R14, alimentation du pH-mètre…) sont listées dans la partie V1 des [points ouverts](../00_gestion_projet/points_ouverts.md).
