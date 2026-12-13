# Machine V2 : version principale

**État : en conception.** C'est sur cette version que l'équipe travaille. La [V1](../machine_v1/README.md) reste disponible et modifiable à côté.

## Pourquoi une V2 ?

La V1 a atteint la phase 2 de la [feuille de route](../00_gestion_projet/feuille_de_route.md), l'instrumentation. C'est là que l'équipe a constaté que **ses instruments n'étaient pas fiables**. De nouveaux instruments ont été commandés et l'ensemble de la structure a évolué : plutôt que de corriger la V1, on repart sur une V2 ([DEC-008](../00_gestion_projet/registre_decisions.md)).

## Contenu

| Section | État | Première chose à y mettre |
|---|---|---|
| [01 Cahier des charges](01_cahier_des_charges/README.md) | 🟡 Repris de la V1, à réviser | Cibles de fiabilité des instruments (ENF-09) |
| [02 Architecture](02_architecture/README.md) | ⚪ Vide | Nouveau diagramme de blocs |
| [03 Électrique](03_electrique/README.md) | ⚪ Vide | Choix : nouvelle carte, ou carte V1 modifiée |
| [04 Mécanique](04_mecanique/README.md) | ⚪ Vide | Description et CAO de la nouvelle structure |
| [05 Logiciel](05_logiciel/README.md) | ⚪ Vide | Code existant, s'il est repris |
| [06 Nomenclature](06_nomenclature/README.md) | ⚪ Tableau prêt, sans pièces | **Les instruments déjà commandés** |
| [07 Essais](07_essais/README.md) | ⚪ Plan prêt, aucun essai | Qualification des nouveaux instruments (ESS-16) |

Légende : ✅ fait · 🟡 en cours · ⚪ à faire.

## Que reprend-on de la V1 ?

À remplir en équipe (PO-20 dans les [points ouverts](../00_gestion_projet/points_ouverts.md)). Choix possibles : **repris tel quel**, **modifié**, **remplacé**.

| Élément | En V1 | En V2 | Raison |
|---|---|---|---|
| Instruments de mesure | pH, conductivité, oxygène dissous, température ([détail](../machine_v1/03_electrique/README.md#capteurs)) | **Remplacés** : nouveaux instruments commandés, références à saisir | Instruments de la V1 jugés non fiables |
| Structure de la machine | [Caisson en bois et façades imprimées en 3D](../machine_v1/04_mecanique/README.md) | **A évolué**, à décrire | |
| Carte de contrôle | [Rév. A, ESP32](../machine_v1/03_electrique/carte_de_controle/README.md) | À décider | |
| Pompes doseuses | 4 pompes péristaltiques 12 V | À décider | |
| Sorties 120 V | 3 relais statiques | À décider | |
| Supervision | Ordinateur, serveur et interface web | À décider | |
| Hydraulique | [Réservoir de 100 L](../machine_v1/04_mecanique/hydraulique/README.md) | À décider | |

## Leçons de la V1

1. **Qualifier chaque instrument sur banc avant de l'intégrer** (ESS-16). C'est la raison d'être de la V2.
2. Fixer l'affectation des capteurs aux entrées **avant** de dessiner la carte : la V1 avait 4 capteurs pour 3 entrées analogiques (PO-05).
3. Garder une seule source pour le câblage : deux diagrammes de la V1 se contredisent (PO-04).
4. Prévoir le fusible et l'interrupteur dès la conception (PO-12), en visant la certification.
5. Versionner le code et les sources KiCad dès le premier jour (PO-01).

## Reprendre un élément de la V1

**Copier** le fichier de `machine_v1/` vers la même section de `machine_v2/`, puis modifier la copie. Ne pas déplacer l'original : la V1 doit rester complète.
