# Procédure d'assemblage de la V1

> **Version de travail**, reconstituée à partir du prototype 1. Chaque assemblage doit l'améliorer : ajouter des photos à chaque étape, noter le temps réel passé, préciser les couples de serrage et les longueurs de fils. Le temps mesuré sert au [coût de revient](../09_finances/cout_de_revient.md).

## Sécurité
- Ne **jamais** brancher la machine au secteur pendant l'assemblage. La première mise sous tension se fait à l'étape 8, en suivant la procédure.
- Le travail sur la partie 120 V doit être fait ou vérifié par une personne qualifiée.

## Outillage
Fer à souder, multimètre, pince à dénuder, pince à sertir (cosses et embouts), tournevis, perceuse, imprimante 3D, alimentation de laboratoire avec limitation de courant.

## Étapes

| # | Étape | Détails | Temps (min) |
|:-:|---|---|--:|
| 1 | **Préparer la carte de contrôle** | Souder les connecteurs J1, J8, J9 (et J2, J3 si utilisés) et le support de l'ESP32. Inspection visuelle. | |
| 2 | **Mise en service de la carte seule** | Suivre la [mise en service d'une carte neuve](03_electrique/carte_de_controle/README.md#mise-en-service-dune-carte-neuve) : 5 V, shunt de pH, sorties à l'arrêt au démarrage. Téléverser le micrologiciel (noter sa version). | |
| 3 | **Fabriquer le boîtier** | Assembler le caisson en bois, appliquer la finition. Imprimer la façade avant, le panneau supérieur, le panneau arrière et les supports ([boîtier](04_mecanique/boitier/README.md)). | |
| 4 | **Monter les éléments sur les panneaux** | Façade : transmetteur de pH (découpe 92 × 92 mm), écran TFT. Dessus : 4 pompes doseuses. Arrière : embase C14 avec fusible, prise de la pompe, 2 sorties C7. Côté : ventilateur. | |
| 5 | **Monter le fond** | Rail DIN et borniers (phase en gris, neutre en bleu), goulottes, bloc d'alimentation sur son support, 3 relais statiques, bornier de répartition 12 V, carte de contrôle sur entretoises M3. | |
| 6 | **Câbler la partie 120 V** | C14 → fusible → borniers → bloc d'alimentation, transmetteur de pH, entrées de charge des relais → prises de sortie. Terre reliée à toutes les parties métalliques. Code de couleurs : noir (phase), blanc (neutre), vert (terre). **Vérifier l'affectation des relais (PO-04).** | |
| 7 | **Câbler la basse tension** | 12 V → J9. J1 → pompes P1 à P4 et ventilateur (respecter + et −). J8 → commandes des relais (R1 à R3), sortie 4–20 mA du transmetteur vers A1, capteurs vers A2 et A3, écran TFT. Étiqueter chaque fil. | |
| 8 | **Vérifications avant mise sous tension** | Continuité de la terre entre la broche de terre de C14 et chaque partie métallique. Aucun court-circuit entre phase, neutre et terre (ohmmètre). Aucun court-circuit entre +12 V et la masse. Serrage de toutes les bornes. | |
| 9 | **Première mise sous tension** | Si possible, à travers une prise protégée par un DDFT. Vérifier le 12 V, puis le démarrage de l'ESP32 et l'affichage. Toutes les sorties doivent rester à l'arrêt. | |
| 10 | **Raccordements hydrauliques** | Tubes d'aspiration et de refoulement des pompes doseuses, clapets anti-retour. Sondes prêtes, électrode de pH dans sa solution de conservation. | |
| 11 | **Configuration** | Wi-Fi, affectation des pompes selon la fiche de commande, coefficients d'étalonnage. | |
| 12 | **Remplir la nomenclature telle que construite** | Dans le dossier de la machine : références et numéros de série réellement montés, version du micrologiciel, révision de la carte. | |
| | **Temps total** | | |

## Photos de référence

| Intérieur câblé (prototype 1) | Façade avant |
|---|---|
| <img src="../10_journal/photos/2026/PXL_20260508_174301336.jpg" width="100%"> | <img src="../10_journal/photos/2026/PXL_20260327_035023007.jpg" width="70%"> |

Pour l'interconnexion complète, voir le [diagramme de branchement](03_electrique/README.md#diagramme-de-branchement-complet).
