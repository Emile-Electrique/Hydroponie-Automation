# V2 · 03 · Électrique et électronique

Référence : la [section électrique de la V1](../../machine_v1/03_electrique/README.md).

## Décidé
- **Capteur** : transmetteur PHEC 5-en-1 (pH, conductivité, température), alimenté en 12 V.
- **Liaison** : RS485 vers l'ESP32, par un module convertisseur à commutation automatique.
- **Dosage** : pompes péristaltiques INTLLAB 12 V.

Le raccordement borne par borne est dans les [interfaces](../02_architecture/interfaces.md).

## Installation du transmetteur
- Montage sur **rail DIN de 35 mm**, comme celui de la V1. Encombrement : 88 × 54 × 59 mm, à prévoir avec la place du connecteur BNC en dessous.
- Garder le connecteur BNC **propre et sec** : l'humidité à cet endroit fausse la mesure du pH.
- Éloigner les câbles des électrodes de ceux des pompes et du secteur. Câbles fournis : 5 m.

## À décider
- [ ] Réutiliser la carte V1 rév. A ? Le capteur ne demande que **deux broches libres**, déjà accessibles sur J8 ([proposition](../02_architecture/interfaces.md#3-broches-proposées-à-valider)).
- [ ] Protection de l'entrée secteur : fusible et interrupteur.
- [ ] Composants certifiés, en vue d'une vente (risque R-03 du [registre](../../00_gestion_projet/registre_risques.md)).

## À produire
- [ ] Schéma électrique : sources KiCad **et** export PDF.
- [ ] PCB et fichiers de fabrication, si une nouvelle carte est nécessaire. La [liste de revue avant fabrication](../../machine_v1/03_electrique/carte_de_controle/README.md#critères-de-conception-pour-la-fabrication-revue-de-la-rév-b) de la V1 reste valable.
- [ ] Un seul diagramme de branchement, vérifié sur la machine.
