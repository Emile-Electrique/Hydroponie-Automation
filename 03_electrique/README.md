# 03 · Électrique et électronique

Cette section contient tout ce qu'il faut pour **comprendre, fabriquer et câbler** la partie électrique de la machine.

| Sous-dossier | Contenu |
|---|---|
| [`carte_de_controle/`](carte_de_controle/README.md) | La carte maison qui porte l'ESP32 : schéma, PCB, fichiers de fabrication, photos |
| [`schemas_de_branchement/`](schemas_de_branchement/) | Branchements à jour : [capteur de niveau VL53L0X](schemas_de_branchement/capteur_vl53l0x.md). Le schéma d'ensemble reste **à ajouter** |
| [`Archive/`](Archive/) | Anciens diagrammes de branchement, conservés pour référence |

## Vue d'ensemble

La machine comporte trois domaines électriques, à garder **physiquement séparés** dans le boîtier :

| Domaine | Tension | Contenu | Précautions |
|---|---|---|---|
| **Secteur** | 120 V c.a. | Embase C14, bloc d'alimentation, relais statiques, prises de sortie | Conducteurs de calibre adapté, bornes protégées, mise à la terre, fusible |
| **Puissance basse tension** | 12 V c.c. | Pompes doseuses, capteur PHEC, entrée de la carte | Diodes de roue libre (sur la carte), câbles de section suffisante |
| **Signaux** | 3,3 V / 5 V | ESP32, module RS485, commandes des relais | Câbles éloignés des fils de puissance, masse soignée |

### Chaîne d'alimentation

```
120 V c.a. ─► embase C14 ─► bloc S-120-12 (12 V, 10 A) ─► J9 de la carte ─► LMR51430 (12 → 5 V) ─► ESP32 (VIN) ─► régulateur 3,3 V du module
                    │
                    └─► relais statiques ─► prise (circulation) et sorties C7 (éclairage)
```

Le capteur PHEC est aussi alimenté en 12 V. Sa masse est commune avec celle de la carte.

## Broches

Le tableau des broches est dans la [section logicielle](../05_logiciel/README.md#broches), car il vient directement du programme.

> ⚠️ Les numéros de pompe du programme **ne suivent pas** ceux imprimés sur la carte : la pompe P1 du programme est sur la borne F1.

## Schémas de branchement

Les anciens diagrammes sont dans [`Archive/`](Archive/). Ils montrent les instruments du premier prototype (transmetteur de pH, sondes analogiques, écran) et **ne correspondent plus à la machine**. Un nouveau schéma reste à produire (PO-04).

## Capteurs

| Grandeur | Appareil | Liaison |
|---|---|---|
| pH, conductivité, température | Transmetteur **PHEC 5-en-1**, 12 V, et ses deux électrodes | RS485 vers l'ESP32, par un module convertisseur alimenté en **3,3 V** |
| Niveau de la solution (hydro-node2) | Télémètre **VL53L0X**, 3,3 V, au-dessus du liquide | I²C sur les bornes R4 (SDA), DC (SCL) et RST (XSHUT) : [branchement](schemas_de_branchement/capteur_vl53l0x.md) |

Le raccordement borne par borne est dans la [fiche du capteur](../05_logiciel/capteur_phec_modbus.md#câblage).

- Montage sur **rail DIN de 35 mm**. Encombrement : 88 × 54 × 59 mm, plus la place du connecteur BNC en dessous.
- Garder le connecteur BNC **propre et sec** : l'humidité à cet endroit fausse la mesure du pH.
- Éloigner les câbles des électrodes de ceux des pompes et du secteur.

## Actionneurs

| Actionneur | Commande | Caractéristiques |
|---|---|---|
| Pompes doseuses P1 à P4 | MOSFET côté bas (J1) | INTLLAB, 12 V ; courant et débit à vérifier (PO-26). Chaque sortie de la carte est prévue pour 2 A |
| Pompe submersible | Relais statique sur R1 (GPIO 25), prise 120 V | Circulation et brassage du réservoir |
| Éclairage, voies 1 et 2 | Relais statiques sur R2 et R3 (GPIO 26 et 27), sorties C7. **hydro-node seulement** : hydro-node2 n'a rien sur R2 et R3 | Tout éclairage horticole 120 V |

Ce qui est branché sur R2 et R3 se déclare dans la page web de chaque machine (*Éclairage*, case « Relais branché »). Une sortie déclarée non branchée reste à l'arrêt.

Le ventilateur du boîtier n'est pas commandé par le programme.

## Câblage et conventions

Constaté sur le premier prototype, à respecter sur les machines suivantes :

| Usage | Couleur |
|---|---|
| Secteur : phase | Noir |
| Secteur : neutre | Blanc |
| Secteur : terre | Vert |
| Basse tension : + (12 V, 3,3 V) | Rouge |
| Basse tension : masse | Bleu ou noir |
| Signal | Vert ou autre couleur, documentée dans le diagramme |

- Bornes de répartition sur **rail DIN** (bleu pour le neutre, gris pour la phase) et fils rangés dans des **goulottes**.
- Embouts de câblage (*ferrules*) sur tous les fils multibrins serrés dans une borne.
- Chaque fil sortant du boîtier est **étiqueté** aux deux extrémités (ex. `P1+`, `SSR2-L`).
- Les câbles des électrodes passent loin des fils des pompes et du secteur.
- Les connexions externes sont détrompées et maintenues mécaniquement (borniers enfichables, serre-câbles).

## Améliorations prévues (rév. B)

- Fusible et interrupteur sur l'entrée secteur (PO-12).
- Alimentation 3,3 V plus solide : elle faiblit probablement quand le Wi-Fi émet à pleine puissance (PO-27).
- Connecteur dédié au module RS485, à la place des bornes prévues pour l'écran.
- Numéros de pompe identiques sur la carte et dans le programme (PO-02).
- Points de test sur chaque sortie.
