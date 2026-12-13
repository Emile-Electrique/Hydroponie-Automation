# Carte de contrôle (rév. A)

Carte maison qui accueille le module ESP32 et regroupe la régulation de tension, les sorties de puissance 12 V, l'interface des capteurs et les connecteurs vers le reste de la machine.

<p align="center">
  <img src="pcb/apercu_2d.png" alt="Aperçu 2D du PCB" width="48%">
  &nbsp;
  <img src="pcb/dimensions.png" alt="Dimensions du PCB" width="48%">
</p>

## Caractéristiques

| Paramètre | Valeur |
|---|---|
| Révision | A (fichiers de production du 2026-04-02) |
| Outil de conception | KiCad 9.0.5 (projet `load_switch`) |
| Dimensions | 100 × 100 mm, coins arrondis |
| Fixation | 4 trous M3, entraxe 80 × 80 mm |
| Empilement | 4 couches, épaisseur 1,6 mm |
| Alimentation | 12 V c.c. par J9 |
| Microcontrôleur | Module ESP32 DevKitC 30 broches (enfiché) |
| Sorties de puissance | 5 × 12 V côté bas, 2 A par sortie |
| Entrées analogiques | 3 (A1 à A3), dont A1 avec shunt 4–20 mA |
| Commandes de relais | 4 (R1 à R4) |
| Fabricant | JLCPCB (PCB et assemblage des CMS) |

## Blocs fonctionnels

| Bloc | Composants | Description |
|---|---|---|
| Entrée 12 V | J9, C1 (et C2 au schéma) 330 µF 25 V | Découplage de l'alimentation d'entrée |
| Convertisseur 12 → 5 V | U2 LMR51430, L1 3,3 µH (XAL4030), C3–C7, R12 100 kΩ / R13 13,7 kΩ | Convertisseur abaisseur synchrone de 3 A ; le diviseur R12/R13 fixe la sortie à environ 5 V et alimente le VIN de l'ESP32 |
| Sorties de puissance | Q1–Q5 CSD17318Q2, R1–R10, D1–D5 SS14 | MOSFET canal N côté bas : résistance de grille de 100 Ω, rappel de 10 kΩ, diode Schottky de roue libre par sortie |
| Interface des capteurs | R11 150 Ω (A1), R14 150 Ω (A2, au schéma) | Conversion courant → tension pour les boucles 4–20 mA |
| Connecteurs | J1, J8, J9 (Phoenix), J2, J3 (barrettes) | Voir les [interfaces](../../02_architecture/interfaces.md#1-connecteurs-de-la-carte-de-contrôle) |

## Fichiers

| Dossier | Contenu | Usage |
|---|---|---|
| [`schema/`](schema/) | [Schéma électrique (PDF)](schema/schema_electrique_carte_de_controle.pdf), aperçu PNG | Comprendre et dépanner |
| [`pcb/`](pcb/) | Couches de cuivre 1 à 4, sérigraphie, aperçu 2D, cotes | Vérifier le routage, intégration mécanique |
| [`fabrication/`](fabrication/) | `bom.csv` et `positions.csv` (format JLCPCB), `production.zip` (Gerber, perçage, netlist) | Commander la carte |
| [`images/`](images/) | Désignation des broches | Câblage |
| [`photos/`](photos/) | Photos de la carte assemblée | |
| [`kicad/`](kicad/) | **Sources KiCad, à ajouter** (PO-01) | Modifier la carte |

Modèle 3D de la carte : [`04_mecanique/cao/composants/carte_de_controle_3d.step`](../../04_mecanique/cao/composants/carte_de_controle_3d.step).

<p align="center">
  <img src="schema/schema_electrique_carte_de_controle.png" alt="Schéma électrique de la carte de contrôle" width="90%">
</p>

## Commander la carte (JLCPCB)

1. Téléverser le fichier Gerber contenu dans `fabrication/production.zip` (`production/load_switch.zip`).
2. Options : 4 couches, 1,6 mm, finition au choix de l'équipe (à consigner dans la nomenclature).
3. Activer l'assemblage (PCBA) et téléverser `bom.csv` et `positions.csv`.
4. Vérifier le placement et l'orientation de chaque composant dans l'aperçu de JLCPCB, en particulier U2, Q1–Q5 et D1–D5.
5. Les pièces sans numéro LCSC (J1, J2, J3, J8, J9, U1) sont achetées à part et soudées à la main (voir la [nomenclature de la carte](../../06_nomenclature/nomenclature_carte_controle.csv)).
6. Enregistrer la commande dans le [registre des dépenses](../../../09_finances/registre_depenses.csv).

> Avant de recommander : corriger les écarts entre le schéma et la nomenclature de fabrication (R14, C2, tension de C4 et C5). Voir PO-07.

## Mise en service d'une carte neuve

1. Inspection visuelle : ponts de soudure, orientation des diodes et du condensateur C1.
2. **Sans l'ESP32**, alimenter en 12 V avec un limiteur de courant (≈ 200 mA) : vérifier 5,0 V ± 0,1 V à la sortie du convertisseur.
3. Mesurer la tension aux bornes de R11 avec une source de 4 et de 20 mA : 0,60 V et 3,00 V attendus.
4. Insérer l'ESP32, téléverser le micrologiciel, puis vérifier que **toutes les sorties restent à l'arrêt au démarrage**.
5. Commander chaque sortie une à une avec une charge factice, et noter la correspondance réelle entre le GPIO et la sortie (PO-02).
6. Consigner les résultats dans un rapport d'essai ([07_essais](../../07_essais/README.md)).

## Critères de conception pour la fabrication (revue de la rév. B)

À cocher lors de la revue de conception, avant de commander une nouvelle révision :
- [ ] Séparation nette entre la logique basse tension et les pistes de puissance ; mesures analogiques éloignées de la commutation des pompes et de l'antenne Wi-Fi.
- [ ] Courants et tensions nominaux des borniers adaptés aux charges.
- [ ] Entrées analogiques protégées (TVS, filtre RC).
- [ ] Point de test sur chaque entrée de capteur et chaque sortie.
- [ ] Boîtiers de composants standard, disponibles en stock chez LCSC (catalogue de base de JLCPCB de préférence).
- [ ] Règles de conception du fabricant respectées (largeur des pistes, isolement, perçages, vias) ; contrôle DRC sans erreur.
- [ ] Orientation cohérente des composants ; sérigraphie claire (nom de chaque borne, polarité, révision, date).
- [ ] Accès au port de programmation et au bouton de réinitialisation, carte installée.
- [ ] Trous de fixation compatibles avec le boîtier (entraxe de 80 × 80 mm conservé ou documenté).
- [ ] Protection contre l'humidité envisagée (vernis de tropicalisation).
- [ ] Composants critiques disponibles chez au moins deux fournisseurs.
- [ ] Compatibilité avec l'assemblage automatique (CMS sur une seule face si possible).

## Historique des révisions

| Rév. | Date | Changements | Statut |
|---|---|---|---|
| A | 2026-04-02 | Première version : ESP32, convertisseur 5 V, 5 sorties MOSFET, 3 entrées analogiques, 4 commandes de relais, écran SPI | Fabriquée, en service sur le prototype 1 |
| B | | Voir les « Améliorations prévues » dans le [README électrique](../README.md#améliorations-prévues-rév-b) et les [points ouverts](../../../00_gestion_projet/points_ouverts.md) | À concevoir |
