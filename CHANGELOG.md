# Historique des versions

Changements importants de la **machine** et de sa documentation. Le récit détaillé est dans le [log](10_log/README.md). Les versions complètes de la machine seront étiquetées dans Git (`machine-vX.Y`).

## En cours

**Machine**
- 2026-12-16 : version `044fbffc`, installée sur `hydro-node2`. Capteur de niveau VL53L0X lu sur la solution nutritive ([branchement](03_electrique/schemas_de_branchement/capteur_vl53l0x.md)) : il redémarre correctement après un changement de réglage, et sa mesure est trois fois moins bruitée. Les relais de lumière R2 et R3 se déclarent branchés ou non pour chaque machine : hydro-node2 n'en a aucun.
- 2026-12-13 : page web, version `03e13018` : reprise d'une session après une coupure de courant, vérification des doses interrompues. Incluse dans `044fbffc`.
- 2026-11-21 : deuxième carte programmée (`hydro-node2`), chaque machine a son nom.
- 2026-11-20 : page web réorganisée, deux réservoirs, horloge DS3231 facultative.
- 2026-11-17 : capteur PHEC 5-en-1 installé et lu en RS485 ([DEC-011](00_gestion_projet/registre_decisions.md)). Il remplace les deux capteurs analogiques.

**Dépôt**
- 2026-12-13 : [description de l'architecture](02_architecture/README.md) et [manuel d'utilisation](02_architecture/manuel_utilisation.md).
- 2026-12-13 : code source du programme [`hydro-node`](05_logiciel/README.md) ajouté au dépôt.
- 2026-12-13 : un seul projet actif, premier prototype archivé ([DEC-013](00_gestion_projet/registre_decisions.md)).
- 2026-12-13 : ancienne section « architecture » supprimée, section logicielle réécrite à partir du code.
- 2026-12-13 : [BOM dans Google Sheets](06_BOM/README.md), avec suivi des liens, des stocks et des prix.
- 2026-12-13 : dépôt restructuré en français, licence MIT.

## Premier prototype : mars à juin 2026

- Boîtier en bois, carte de contrôle rév. A, 4 pompes doseuses, 3 relais statiques, transmetteur de pH 4–20 mA.
- Première culture de laitue en juin 2026 ([récit](10_log/2026-06-21_premier-prototype.md)).
