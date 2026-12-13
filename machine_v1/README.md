# Machine V1 (prototype 1)

<p align="center">
  <img src="log/photos/PXL_20260621_202005503.jpg" alt="La machine V1 en fonctionnement" width="40%">
  &nbsp;
  <img src="log/photos/PXL_20260508_174301336.jpg" alt="Intérieur de la machine V1" width="54%">
</p>

**État : construite et documentée, remplacée par la [V2](../machine_v2/README.md) comme version principale.** Ces documents restent modifiables : on peut les corriger, les compléter et s'en servir comme base.

## Bilan

| | |
|---|---|
| **Période** | Construction de mars à mai 2026, première culture en juin 2026 |
| **Phases atteintes** | 0 (concept) et 1 (prototype) terminées. Phase 2 (instrumentation fiable) arrêtée |
| **Raison de l'arrêt** | La mesure du pH était **fortement perturbée dès que la sonde de conductivité était dans l'eau** |
| **Suite** | La V2 utilise un [capteur intégré](../machine_v2/02_architecture/README.md) pour les deux mesures |

> **Cause probable** *(hypothèse, non mesurée)* : deux appareils séparés partageaient la même solution. La sonde de conductivité y fait circuler un courant, qui peut atteindre l'électrode de pH et créer une boucle de masse entre les deux circuits. Si la V1 est remise en service, ne jamais laisser les deux sondes dans l'eau en même temps pendant une mesure de pH.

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
| [**Log**](log/README.md) | Notes datées, photos et vlogs sur la V1 |

## Avant de modifier ou de remettre en service la V1
Les incohérences connues (broches des pompes, affectation des relais, résistance R14, alimentation du pH-mètre…) sont listées dans la partie V1 des [points ouverts](../00_gestion_projet/points_ouverts.md).
