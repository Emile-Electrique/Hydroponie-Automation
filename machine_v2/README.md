# Machine V2 : version principale

<p align="center">
  <img src="04_mecanique/cao/assemblage/apercu_assemblage_v5.png" alt="Aperçu du modèle 3D de la V2" width="38%">
</p>

**État : en conception.** C'est sur cette version que l'équipe travaille. La [V1](../machine_v1/README.md) reste disponible et modifiable à côté.

## Pourquoi une V2 ?

Sur la V1, la mesure du pH était **fortement perturbée dès que la sonde de conductivité était dans l'eau**. La V2 utilise donc un seul capteur intégré pour le pH, la conductivité et la température. La structure a aussi évolué. Le récit complet est dans le [log](log/2026-12-13_passage-a-la-v2.md).

## Contenu

| Section | État | Prochaine étape |
|---|---|---|
| [01 Cahier des charges](01_cahier_des_charges/README.md) | 🟡 Repris de la V1, à réviser | Trancher la mesure de l'oxygène dissous (PO-24) |
| [02 Architecture](02_architecture/README.md) | 🟡 Chaîne de mesure définie, [câblage](02_architecture/interfaces.md) proposé | Diagramme de blocs complet |
| [03 Électrique](03_electrique/README.md) | 🟡 Capteur et liaison choisis | Décider si la carte V1 est réutilisée |
| [04 Mécanique](04_mecanique/README.md) | 🟡 Modèles v4 et v5 | Matériaux, diamètres, emplacements |
| [05 Logiciel](05_logiciel/README.md) | 🟡 [Fiche Modbus du capteur](05_logiciel/capteur_phec_modbus.md) prête | Lire le capteur depuis l'ESP32 |
| [06 Nomenclature](06_nomenclature/README.md) | 🟡 [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) : mesure et dosage | **Vérifier la constante K** (PO-23) |
| [07 Essais](07_essais/README.md) | ⚪ Aucun essai | Test d'interférence (ESS-16) |
| [**Log**](log/README.md) | | Notes et vlogs des contributeurs |

Légende : ✅ fait · 🟡 en cours · ⚪ à faire.

## Que reprend-on de la V1 ?

Choix possibles : **repris tel quel**, **modifié**, **remplacé**. Les lignes « À décider » correspondent au point ouvert PO-20.

| Élément | En V1 | En V2 | Raison |
|---|---|---|---|
| pH, conductivité, température | Appareils séparés ([détail](../machine_v1/03_electrique/README.md#capteurs)) | **Remplacés** par le capteur PHEC 5-en-1 | Interférence entre les sondes |
| Oxygène dissous | Atlas Surveyor | À décider (PO-24) | Absent du capteur 5-en-1 |
| Pompes doseuses | 4 pompes péristaltiques 12 V | Pompes INTLLAB 12 V | |
| Structure | [Caisson en bois](../machine_v1/04_mecanique/README.md), à côté d'une étagère existante | **Remplacée** : châssis en profilés, [modèle v5](04_mecanique/README.md) | |
| Contrôleur | ESP32 | **Repris** : ESP32 | |
| Carte de contrôle | [Rév. A](../machine_v1/03_electrique/carte_de_controle/README.md) | À décider : compatible avec le nouveau capteur | |
| Sorties 120 V | 3 relais statiques | À décider | |
| Supervision | Ordinateur, serveur et interface web | À décider | |

## Leçons de la V1

1. **Tester les capteurs ensemble, dans le même bac**, et pas seulement un par un (ESS-16).
2. Garder une seule source pour le câblage : deux diagrammes de la V1 se contredisent (PO-04).
3. Prévoir le fusible et l'interrupteur dès la conception (PO-12), en visant la certification.
4. Versionner le code et les sources KiCad dès le premier jour (PO-01).

## Reprendre un élément de la V1

**Copier** le fichier de `machine_v1/` vers la même section de `machine_v2/`, puis modifier la copie. Ne pas déplacer l'original : la V1 doit rester complète.
