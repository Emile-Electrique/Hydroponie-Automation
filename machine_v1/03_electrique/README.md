# V1 · 03 · Électrique et électronique

Cette section contient tout ce qu'il faut pour **comprendre, fabriquer et câbler** la partie électrique de la machine.

| Sous-dossier | Contenu |
|---|---|
| [`carte_de_controle/`](carte_de_controle/README.md) | La carte maison qui porte l'ESP32 : schéma, PCB, fichiers de fabrication, photos |
| [`schemas_de_branchement/`](schemas_de_branchement/) | Raccordement des capteurs, des actionneurs et de l'alimentation à l'intérieur du boîtier |

## Vue d'ensemble

La machine comporte trois domaines électriques, à garder **physiquement séparés** dans le boîtier :

| Domaine | Tension | Contenu | Précautions |
|---|---|---|---|
| **Secteur** | 120 V c.a. | Embase C14, bloc d'alimentation, relais statiques, prises de sortie, transmetteur de pH | Conducteurs de calibre adapté, bornes protégées, mise à la terre, fusible |
| **Puissance basse tension** | 12 V c.c. | Pompes doseuses, ventilateur, entrée de la carte | Diodes de roue libre (sur la carte), câbles de section suffisante |
| **Signaux** | 3,3 V / 5 V | ESP32, capteurs, écran, commandes des relais | Câbles éloignés des fils de puissance, masse soignée |

### Chaîne d'alimentation

```
120 V c.a. ─► embase C14 ─► bloc S-120-12 (12 V, 10 A) ─► J9 de la carte ─► LMR51430 (12 → 5 V) ─► ESP32 (VIN) ─► régulateur 3,3 V du module
                    │
                    ├─► relais statiques ─► prise (circulation) et sorties C7 (éclairage)
                    └─► transmetteur de pH (alimentation secteur séparée)
```

## Schémas de branchement

### Alimentation et entrées (capteurs)
<img src="schemas_de_branchement/diagramme_des_entrees.png" alt="Diagramme des entrées" width="85%">

[PDF](schemas_de_branchement/diagramme_des_entrees.pdf)

### Alimentation et sorties (pompes, ventilateur, relais)
<img src="schemas_de_branchement/diagramme_des_sorties.png" alt="Diagramme des sorties" width="85%">

[PDF](schemas_de_branchement/diagramme_des_sorties.pdf)

### Diagramme de branchement complet
<img src="schemas_de_branchement/diagramme_de_branchement.png" alt="Diagramme de branchement complet" width="85%">

[PDF](schemas_de_branchement/diagramme_de_branchement.pdf)

> ⚠️ Les diagrammes des sorties et de branchement ne relient pas les mêmes relais à la prise de la pompe submersible. Voir PO-04 dans les [points ouverts](../../00_gestion_projet/points_ouverts.md) avant de câbler une nouvelle machine.

## Capteurs

| Grandeur | Capteur | Signal | Entrée | Notes |
|---|---|---|---|---|
| pH | Transmetteur QiWei PH-110 et électrode à connecteur BNC | 4–20 mA isolé | A1 (GPIO 34) | Afficheur local ; alimenté en secteur (PO-11) ; conversion détaillée dans les [interfaces](../02_architecture/interfaces.md#conversion-du-signal-de-ph-a1) |
| Conductivité (CE) | Module analogique de type TDS | 0–2,3 V environ | A2 ou A3 (PO-05) | Compensation en température nécessaire |
| Oxygène dissous (OD) | Atlas Scientific Surveyor (analogique) et sonde galvanique | Tension analogique | A2 ou A3 (PO-05) | Mesure en % de saturation seulement ([fiche](../../11_references/fiches_techniques/capteur_oxygene_dissous/Surveyor-DO-datasheet.pdf)) |
| Température de l'eau | DS18B20 étanche | Numérique 1-Wire | À définir (PO-05, PO-06) | ±0,5 °C ; rappel de 4,7 kΩ au 3,3 V requis |

**Pourquoi garder les valeurs brutes ?** La mesure du pH est sensible à l'état de la sonde, à la température, à l'encrassement et aux parasites électriques. En conservant la valeur brute de l'ADC, la tension et le courant de boucle à côté de la valeur convertie, on peut distinguer une sonde défaillante d'une erreur d'étalonnage ou de traitement.

## Actionneurs

| Actionneur | Commande | Caractéristiques |
|---|---|---|
| Pompes doseuses P1 à P4 | MOSFET côté bas (J1) | Kamoer NKP, 12 V, environ 0,25 A ; débit de l'ordre de 30 à 60 mL/min selon le tube ([fiche](../../11_references/fiches_techniques/pompes_peristaltiques/Kamoer_NKP_fiche_technique.pdf)) |
| Ventilateur F1 | MOSFET côté bas (J1) | 12 V |
| Pompe submersible | Relais statique, prise 120 V | Circulation et brassage du réservoir |
| Éclairage, voies 1 et 2 | Relais statiques, sorties C7 | Tout éclairage horticole 120 V, y compris la lampe à spectre dynamique (option) |

## Câblage et conventions

Constaté sur le prototype 1, à respecter sur les machines suivantes :

| Usage | Couleur |
|---|---|
| Secteur : phase | Noir |
| Secteur : neutre | Blanc |
| Secteur : terre | Vert |
| Basse tension : + (12 V, 3,3 V) | Rouge |
| Basse tension : masse | Bleu ou noir |
| Signal | Vert ou autre couleur, documentée dans le diagramme |

- Bornes de répartition sur **rail DIN** (bleu pour le neutre, gris pour la phase sur le prototype 1) et fils rangés dans des **goulottes**.
- Embouts de câblage (*ferrules*) sur tous les fils multibrins serrés dans une borne.
- Chaque fil sortant du boîtier est **étiqueté** aux deux extrémités (ex. `P1+`, `SSR2-L`).
- Les câbles de sonde (BNC du pH, capteurs analogiques) passent loin des fils des pompes et du secteur.
- Les connexions externes sont détrompées et maintenues mécaniquement (borniers enfichables, serre-câbles).

## Améliorations prévues (rév. B)

> Une rév. B de la carte V1 n'est plus planifiée. Cette liste sert surtout de point de départ pour la [V2](../../machine_v2/03_electrique/README.md).

- Fusible et interrupteur sur l'entrée secteur (PO-12).
- Affectation définitive des entrées analogiques et emplacement dédié pour la sonde 1-Wire (PO-05, PO-06).
- Points de test sur chaque entrée de capteur et chaque sortie.
- Protection des entrées analogiques (diodes TVS, filtre RC).
- Réévaluation du shunt de pH (PO-16) et de la commutation de masse du capteur de CE (PO-03).
