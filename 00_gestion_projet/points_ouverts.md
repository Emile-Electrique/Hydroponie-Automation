# Points ouverts

Incohérences relevées dans la documentation, questions techniques à trancher et tâches en suspens. Quand un point est réglé, on le déplace dans la section **Réglés**, avec la date et un lien vers la preuve (commit, rapport d'essai ou décision).

Priorité : 🔴 bloquant pour la phase en cours · 🟠 important · 🟢 amélioration.

## Projet et machine V2

| ID | Prio. | Sujet | Constat | Action proposée |
|---|:-:|---|---|---|
| PO-18 | 🔴 | Nouveaux instruments | Ils sont commandés, mais aucune référence n'est notée dans le dépôt. | Les saisir dans la [nomenclature de la V2](../machine_v2/06_nomenclature/README.md) et dans le [registre des dépenses](../09_finances/registre_depenses.csv) ; ajouter les fiches techniques. |
| PO-19 | 🔴 | Instruments non fiables de la V1 | La raison du passage à la V2 n'est pas documentée : quels instruments, quels symptômes, quelles mesures ? | Compléter l'[entrée de journal](../10_journal/2026/2026-12-13_passage-a-la-v2.md) pendant que c'est frais, pour fixer les critères de l'essai [ESS-16](../machine_v2/07_essais/README.md). |
| PO-20 | 🔴 | Reprise de la V1 | On ne sait pas encore ce qui est repris, modifié ou remplacé (carte, pompes, relais, logiciel…). | Remplir le tableau du [README de la V2](../machine_v2/README.md). |
| PO-21 | 🟠 | Nouvelle structure | La structure a évolué, sans plan ni description dans le dépôt. | Ajouter un croquis ou des photos dans la [section mécanique](../machine_v2/04_mecanique/README.md). |
| PO-17 | 🟠 | Licence open source | Le projet est déclaré open source, mais aucun fichier `LICENSE` n'existe. Sans licence, personne n'a légalement le droit de réutiliser le contenu. | Choisir une licence. Plus simple maintenant, tant qu'il n'y a qu'un seul auteur. |
| PO-22 | 🟠 | Entente | Quatre points restent ambigus : heures passées, calcul des parts, seuil de profitabilité, ordre des paiements. | En discuter, puis compléter l'[entente](equipe_et_roles.md#entente-entre-collaborateurs). |

## Machine V1 : relevés lors de la restructuration du dépôt (2026-12-13)

Ces points viennent de la comparaison entre l'ancien README, le schéma KiCad, la nomenclature de fabrication, les diagrammes et les photos du prototype. Ils sont à **vérifier sur la machine réelle** avant toute correction.

La V1 n'étant plus la version principale, seul PO-01 reste urgent. PO-04, PO-05 et PO-12 sont surtout des erreurs à ne pas refaire en V2.

| ID | Prio. | Sujet | Constat | Action proposée |
|---|:-:|---|---|---|
| PO-01 | 🔴 | Sources absentes | Le dépôt ne contient ni le code du micrologiciel ESP32, ni celui du serveur et de l'interface web, ni les fichiers sources KiCad (`.kicad_sch`, `.kicad_pcb`). Seuls les exports sont présents. | Versionner le code dans [05_logiciel](../machine_v1/05_logiciel/) et les sources KiCad dans [03_electrique/carte_de_controle/kicad](../machine_v1/03_electrique/carte_de_controle/kicad/). |
| PO-02 | 🟠 | Affectation des GPIO des pompes | L'ancien README (prototype filaire) indiquait pompes 1 à 4 = GPIO 4, 2, 15, 16. Sur la carte rév. A, les grilles G1 à G5 sont reliées aux GPIO 17, 16, 15, 2 et 4. D'après le placement, P1 = G1 (GPIO 17) … P4 = G4 (GPIO 2) et F1 = G5 (GPIO 4). | Confirmer par essai (activer chaque GPIO et noter la sortie qui réagit), puis corriger le [tableau des E/S](../machine_v1/02_architecture/interfaces.md). |
| PO-03 | 🟠 | Commande de masse du capteur de CE | L'ancien README décrit un MOSFET sur GPIO 17 qui coupe la masse du capteur de conductivité. Sur la carte rév. A, GPIO 17 commande la pompe P1, et ce circuit n'existe plus. | Décider si la fonction est abandonnée ou à réintégrer en rév. B (registre des décisions). |
| PO-04 | 🟠 | Relais et prises 120 V | Le *diagramme des sorties* relie SSR1 à la prise AC (pompe submersible). Le *diagramme de branchement* relie le relais 3 à la prise AC, et les relais 1 et 2 aux sorties C7. | Vérifier le câblage réel, corriger le diagramme erroné et marquer les prises sur le boîtier. |
| PO-05 | 🟠 | Quatre capteurs pour trois entrées analogiques | Il y a 4 capteurs (pH, OD, CE, température) mais 3 entrées A1–A3. Le *diagramme des entrées* place la température sur A2. Le *diagramme de branchement* montre plutôt l'OD et la CE. | Fixer l'affectation définitive. La sonde DS18B20 est **numérique** (bus 1-Wire) et pourrait utiliser une autre broche libre. |
| PO-06 | 🟠 | R14 et sonde DS18B20 | Le schéma place R14 = 150 Ω entre A2 et la masse (shunt 4–20 mA). Un bus 1-Wire exige au contraire une résistance de **rappel au +3,3 V** (≈ 4,7 kΩ). La DS18B20 ne peut pas fonctionner sur A2 tant que R14 est en place. | Ne pas monter R14 si A2 sert à la DS18B20, ou déplacer la sonde. |
| PO-07 | 🟠 | Nomenclature de fabrication incomplète | `fabrication/bom.csv` ne contient pas **R14** ni **C2** (330 µF), présents au schéma. Les condensateurs C4 et C5 sont notés 16 V au schéma et 25 V dans la nomenclature. | Régénérer la nomenclature depuis KiCad et vérifier la carte assemblée. |
| PO-08 | 🟠 | Pièces sans numéro LCSC | J1, J2, J3, J8, J9 et U1 (ESP32) n'ont pas de référence d'achat. Les borniers Phoenix enfichables ont besoin de leurs **fiches mâles correspondantes**, qui ne figurent nulle part. | Compléter la [nomenclature de la carte](../machine_v1/06_nomenclature/nomenclature_carte_controle.csv). |
| PO-09 | 🟢 | Taille de l'écran TFT | Le diagramme de branchement indique un écran de 1,6 po ; les photos montrent un module SPI de **1,8 po, 128 × 160**. | Confirmer le modèle et le contrôleur (ST7735 ?). |
| PO-10 | 🟢 | Croquis « Demo DO Sensor » | [`Sketch_Demo_DO_Sensor.ino`](../machine_v1/05_logiciel/experiences/Sketch_Demo_DO_Sensor/Sketch_Demo_DO_Sensor.ino) fait en réalité balayer un **servomoteur** sur GPIO 4. Il ne lit pas le capteur d'OD. | Renommer ou remplacer par un vrai croquis de lecture du Surveyor. |
| PO-11 | 🟠 | Alimentation du transmetteur de pH | La fiche technique du QiWei PH-110 annonce une alimentation **220 V c.a. ± 10 %**. La machine le branche sur 120 V c.a. | Vérifier l'étiquette de l'appareil acheté (version 110 V ou universelle ?) et commander la bonne version. |
| PO-12 | 🟠 | Protection de l'entrée secteur | Aucun fusible ni interrupteur n'apparaît sur le diagramme de blocs entre l'embase C14 et le reste du circuit. | Utiliser une embase C14 avec porte-fusible et interrupteur ; dimensionner le fusible. |
| PO-13 | 🟢 | Courant nominal des sorties C7 | Les connecteurs C7 sont prévus pour de faibles courants (2,5 A selon CEI 60320). | Indiquer la puissance maximale d'éclairage par voie dans le manuel. Envisager des prises NEMA 5-15 si l'éclairage dépasse cette limite. |
| PO-14 | 🟢 | Connecteur J3 | J3 expose 3V3, V+, V− et GND, sans fonction documentée. | Documenter l'usage prévu (entrée différentielle ? capteur de CE ?). |
| PO-15 | 🟢 | GPIO 21 / « R4 » | La sérigraphie de J8 montre une sortie « R4 » (GPIO 21) qui n'est utilisée par aucun diagramme. | Documenter : relais de réserve, ou rétroéclairage de l'écran ? |
| PO-16 | 🟢 | Plage de l'ADC | À 20 mA, le shunt de 150 Ω donne 3,0 V, une zone où l'ADC de l'ESP32 est peu linéaire. La plage utile en culture (pH 5,5 à 6,5, soit environ 1,5 à 1,7 V) n'est pas concernée. | Étalonner en plusieurs points ; envisager un shunt de 120 Ω en rév. B. |

## Autres points

| ID | Prio. | Sujet | Constat | Action proposée |
|---|:-:|---|---|---|
| | | | | |

## Réglés

| ID | Date | Résolution |
|---|---|---|
| | | |
