# 2026-06-21 : rétrospective du prototype 1 (mars à juin 2026)

**Auteur(s)** : équipe · **Domaines** : mécanique, électrique, installation, culture

> Ce prototype est aujourd'hui appelé **[machine V1](../../machine_v1/README.md)**.
>
> Entrée rédigée a posteriori, lors de la restructuration du dépôt, à partir des photos datées du prototype. Les légendes décrivent ce que montrent les photos. **Aux membres de l'équipe de compléter** avec leurs souvenirs : difficultés, choix faits en cours de route, temps passé.

## Chronologie en photos

### 2026-03-22 : construction du caisson
Le caisson en bois massif prend forme à l'atelier : cadre ouvert à l'avant et à l'arrière pour accueillir des façades amovibles.

<img src="../photos/2026/PXL_20260322_212532398.jpg" alt="Caisson en bois en construction" width="45%">

### 2026-03-25 : panneaux imprimés en 3D
Assemblage d'un panneau imprimé en 3D avec ses vis et ses éléments, sous haute surveillance.

<img src="../photos/2026/PXL_20260325_021526840.jpg" alt="Panneau imprimé en 3D et superviseur de chantier" width="45%">

### 2026-03-27 : la façade avant
Le transmetteur de pH est encastré dans la façade avant imprimée en 3D, vissée sur le caisson teint. La partie basse de la façade est encore ouverte.

<img src="../photos/2026/PXL_20260327_034252948.jpg" alt="Transmetteur de pH monté dans la façade" width="45%"> <img src="../photos/2026/PXL_20260327_035023007.jpg" alt="Façade avant sur le caisson" width="45%">

### 2026-05-01 : intérieur câblé
Tout est en place : bloc d'alimentation 12 V (KNOA S-120-12), 3 relais statiques SSR-25 DA, rail DIN avec borniers de phase et de neutre, goulottes, carte de contrôle avec l'ESP32 et l'écran TFT, 4 pompes doseuses traversant le dessus, ventilateur sur le côté.

<img src="../photos/2026/PXL_20260501_142236701.jpg" alt="Intérieur câblé du prototype 1" width="70%">

### 2026-05-08 : installation au local
La machine est installée à côté du support de culture à plateaux étagés, au-dessus du réservoir de 100 L.

<img src="../photos/2026/PXL_20260508_174251122.jpg" alt="Support de culture et machine" width="60%"> <img src="../photos/2026/PXL_20260508_174301336.jpg" alt="Intérieur du boîtier, câblage final" width="35%">

### 2026-06-20 : première culture
Les laitues poussent sous l'éclairage du support.

<img src="../photos/2026/PXL_20260620_145852862.jpg" alt="Laitues en croissance" width="70%">

### 2026-06-21 : la machine en fonctionnement
Façade complète avec la fenêtre de l'écran TFT. Les bidons de nutriments sont raccordés aux pompes doseuses. Le transmetteur affiche **6,69 pH pour 11,64 mA**, ce qui concorde avec la conversion linéaire de 4–20 mA vers 0–14 pH ([interfaces](../../machine_v1/02_architecture/interfaces.md#conversion-du-signal-de-ph-a1)). Cela vérifie la conversion, pas l'exactitude de la sonde.

<img src="../photos/2026/PXL_20260621_202005503.jpg" alt="Machine en fonctionnement" width="45%">

## Bilan

### Ce qui a bien marché
- Le jalon de la phase 1 est atteint : la machine pilote une culture réelle.
- Câblage propre et lisible grâce au rail DIN et aux goulottes.
- La carte de contrôle rév. A remplace le câblage volant du premier montage.
- *À compléter…*

### Ce qui a moins bien marché / à améliorer
- **Les instruments se sont révélés non fiables** en phase 2, ce qui a mené à la [V2](2026-12-13_passage-a-la-v2.md).
- Plusieurs écarts entre les schémas, la nomenclature et la machine réelle (voir les [points ouverts](../../00_gestion_projet/points_ouverts.md)).
- Le code et les sources KiCad ne sont pas encore versionnés.
- *À compléter…*

### Ce qu'on change pour la suite
Passage à la V2 : voir la [feuille de route](../../00_gestion_projet/feuille_de_route.md).
