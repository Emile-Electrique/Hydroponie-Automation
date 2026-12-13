# Historique des versions

Ce fichier résume les changements importants de la **machine** et de sa documentation. Le récit détaillé se trouve dans le log de chaque machine ([V2](machine_v2/log/README.md), [V1](machine_v1/log/README.md)).

Format inspiré de [Keep a Changelog](https://keepachangelog.com/fr/1.1.0/). Les versions complètes de la machine sont étiquetées dans Git (`machine-vX.Y`).

## Machine V2 : en conception

- 2026-12-13 : la V2 devient la version principale ([DEC-008](00_gestion_projet/registre_decisions.md)). La V1 est remplacée parce que sa sonde de conductivité perturbait la mesure du pH.
- 2026-12-13 : choix du capteur intégré PHEC 5-en-1 en RS485 (DEC-011), des pompes INTLLAB et des tubes de dosage. Modèles 3D v4 et v5 rattachés à la V2.
- 2026-12-13 : [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) dans Google Sheets, avec suivi des liens, des stocks et des prix.

## Machine V1 : 2026

- Boîtier en bois et façades imprimées en 3D, carte de contrôle rév. A, 4 pompes doseuses, 3 relais statiques, transmetteur de pH 4–20 mA.
- Première culture de laitue en juin 2026 ([rétrospective](machine_v1/log/2026-06-21_retrospective-prototype-1.md)).
- Arrêtée en phase 2 : mesure du pH perturbée par la sonde de conductivité.

## Dépôt

### 2026-12-13 : restructuration

**Ajouté**
- Arborescence en français : sections techniques 01 à 07 par version de la machine (`machine_v1`, `machine_v2`), sections communes pour la gestion, la production, les finances, le journal et les références.
- Cahier des charges, tableau des entrées et sorties, nomenclature commandable, procédures d'étalonnage.
- Finances, processus de production client, log daté pour chaque machine et journal commun.
- Licence MIT (DEC-012).
- Registres de décisions, de risques et de points ouverts ; entente entre collaborateurs.
- Gabarits GitHub pour les Pull Requests et les Issues.

**Modifié**
- Le README anglais a été traduit et réparti dans les sections concernées.
- Les fichiers existants ont été déplacés et renommés sans espaces (historique Git conservé).

**Retiré**
- Dossiers vides hérités du projet de lampe (`firmware/photon_driver_controller`, essais thermiques, oscilloscope…).
- Doublon de l'aperçu 2D du PCB, rangé par erreur dans les fiches techniques de l'ESP32.
