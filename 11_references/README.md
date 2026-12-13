# 11 · Références

## Fiches techniques

Ces documents restent la propriété des fabricants : la licence MIT du projet ne les couvre pas.

### Machine V2

| Composant | Document | Points clés |
|---|---|---|
| Capteur PHEC 5-en-1 (pH, conductivité, température, TDS, salinité) | [Manuel V1.1](fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf), [résumé Modbus](../machine_v2/05_logiciel/capteur_phec_modbus.md) | RS485 Modbus RTU, 9–24 V, pH ±0,02, CE ±1 % de la pleine échelle, rail DIN |
| Module RS485 Hutomwua | *À ajouter* | Puce et tension à vérifier (PO-25) |
| Pompes INTLLAB | *À ajouter* | 12 V c.c. ; débit et courant à vérifier (PO-26) |

### Machine V1

| Composant | Document | Points clés |
|---|---|---|
| Transmetteur de pH QiWei PH-110 | [Fiche technique](fiches_techniques/capteur_ph/QiWei_PH-110_fiche_technique.pdf), [photo](fiches_techniques/capteur_ph/PH-110_photo.jpg) | 0–14 pH, ±0,02 pH, sortie 4–20 mA isolée (charge ≤ 300 Ω), découpe de 92 × 92 mm, ≤ 3 W, **alimentation annoncée 220 V c.a.** (PO-11) |
| Interface d'oxygène dissous Atlas Scientific Surveyor V3.1 | [Fiche technique](fiches_techniques/capteur_oxygene_dissous/Surveyor-DO-datasheet.pdf), [aperçu 1](fiches_techniques/capteur_oxygene_dissous/surveyor_do_apercu_1.png), [aperçu 2](fiches_techniques/capteur_oxygene_dissous/surveyor_do_apercu_2.png) | Sonde galvanique, **% de saturation seulement**, alimentation de 3,3 à 5 V, 0,3 mA |
| Sonde de température DS18B20 | [Fiche technique](fiches_techniques/capteur_temperature/ds18b20.pdf) | Numérique 1-Wire, ±0,5 °C de −10 à +85 °C, rappel de 4,7 kΩ |
| Pompes péristaltiques Kamoer NKP | [Fiche technique](fiches_techniques/pompes_peristaltiques/Kamoer_NKP_fiche_technique.pdf) | Code `DC` = 12 V, 0,25 A ; débit selon le tube ; tube silicone ≥ 200 h, PharMed BPT ≥ 1000 h |
| Capteur de conductivité | *À ajouter* | Identifier le module installé (PO-05) |
| Module ESP32 DevKitC | *À ajouter* | Brochage du module 30 broches |
| Convertisseur LMR51430 | *À ajouter* (Texas Instruments) | Abaisseur synchrone 3 A |
| MOSFET CSD17318Q2 | *À ajouter* (Texas Instruments) | Canal N, 30 V |

Ranger chaque nouvelle fiche dans `fiches_techniques/<composant>/`, avec un nom de fichier sans espaces, et l'ajouter à ce tableau.

## Normes et réglementation (à approfondir)

| Sujet | Référence | Pourquoi |
|---|---|---|
| Installations électriques au Québec | Code de construction du Québec, chapitre V – Électricité (fondé sur le Code canadien de l'électricité, partie I) | Raccordement, prises DDFT en milieu humide |
| Approbation du matériel électrique | Régie du bâtiment du Québec ; organismes de certification accrédités (CSA, UL/cUL, Intertek…) | Obligatoire pour vendre un appareil branché au secteur (risque R-03) |
| Sécurité des appareils de mesure, de commande et de laboratoire | CSA C22.2 n° 61010-1 / CEI 61010-1 | Norme probable pour ce type d'équipement, à confirmer avec un organisme de certification |
| Connecteurs d'appareils | CEI 60320 (C7, C13, C14…) | Courants nominaux des embases et des prises |
| Degrés de protection des boîtiers | CEI 60529 (codes IP) | Protection contre les éclaboussures |

## Bibliographie

Ajouter ici les articles, livres et sites consultés (auteur, titre, année, lien), par exemple sur la nutrition des plantes en hydroponie, la mesure du pH et de la conductivité, ou la régulation de procédés.

| Référence | Sujet | Utilisée pour |
|---|---|---|
| | | |

## Glossaire
Voir [glossaire.md](glossaire.md).
