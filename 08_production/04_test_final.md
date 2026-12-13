# Étape 4 : fiche de test final

> Copier cette fiche dans `dossiers_machines/SH-AAAA-nnn/04_test_final.md`. **Tous** les points doivent être conformes avant l'expédition. En cas d'échec : corriger, puis refaire le test concerné **et** les tests de sécurité.

| | |
|---|---|
| Numéro de série | SH-AAAA-nnn |
| Date | AAAA-MM-JJ |
| Testé par | |
| Révision de la carte / version du programme | rév. _ / v_._._ |

## A. Sécurité électrique (TEST-01) : machine débranchée

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| A1 | Continuité de la terre : broche de terre de C14 vers chaque partie métallique accessible | < 0,1 Ω *(à valider)* | | ☐ |
| A2 | Isolement phase et neutre par rapport à la terre | Aucune continuité (> 10 MΩ au multimètre) | | ☐ |
| A3 | Fusible présent, calibre conforme | Calibre : ___ A | | ☐ |
| A4 | Aucun conducteur sous tension accessible, bornes protégées | Inspection | | ☐ |
| A5 | Fluides séparés du compartiment secteur | Inspection | | ☐ |

## B. Démarrage et état sûr (TEST-02)

| # | Vérification | Critère | OK |
|:-:|---|---|:-:|
| B1 | Mise sous tension | La page web s'ouvre et affiche la version | ☐ |
| B2 | État des sorties au démarrage | Toutes les pompes et tous les relais à l'arrêt | ☐ |
| B3 | Bouton de réinitialisation de l'ESP32 | Aucune sortie ne s'active, **surtout P3** | ☐ |
| B4 | Coupure secteur de 10 s, puis retour | Aucune dose rejouée ; les lumières reprennent leur horaire | ☐ |

## C. Fonctions

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| C1 | Tension 12 V à J9 | 11,8 à 12,6 V | | ☐ |
| C2 | Pompes P1 à P4, une à une | La bonne pompe tourne, reliée au bon flacon | | ☐ |
| C3 | Débit de chaque pompe étalonné | Injection de 10 mL : volume conforme ±5 % | | ☐ |
| C4 | Contenu estimé des flacons | Diminue du volume injecté | | ☐ |
| C5 | Deuxième injection pendant qu'une pompe tourne | Refusée | | ☐ |
| C6 | Circulation | Pompe submersible (ou lampe témoin) commandée | | ☐ |
| C7 | Lumières 1 et 2 | Commandées séparément ; horaire de test respecté | | ☐ |
| C8 | **Arrêter** pendant une injection | La pompe s'arrête immédiatement | | ☐ |

## D. Mesures

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| D1 | pH dans le tampon 6,86 | ±0,1 pH | | ☐ |
| D2 | pH dans le tampon 4,00 | ±0,1 pH | | ☐ |
| D3 | Conductivité dans la solution de 1408 µS/cm | ±5 % | | ☐ |
| D4 | Température de l'eau comparée à un thermomètre de référence | ±0,5 °C | | ☐ |
| D5 | Débrancher le câble RS485 du capteur | Panne signalée, dosage bloqué jusqu'à **Acquitter** | | ☐ |

## E. Communication et interface

| # | Vérification | Critère | OK |
|:-:|---|---|:-:|
| E1 | Première connexion par le Wi-Fi de la machine, puis choix d'un réseau | La page s'ouvre sur les deux | ☐ |
| E2 | Mot de passe du Wi-Fi de la machine | Remplacé, différent de celui d'origine | ☐ |
| E3 | Injection au-delà de la limite de la pompe | Refusée | ☐ |
| E4 | Coupure du Wi-Fi pendant une injection | La pompe s'arrête à l'heure ; le Wi-Fi de la machine revient | ☐ |
| E5 | Page web sur téléphone et sur ordinateur | Mesures en direct, graphique et commandes fonctionnels | ☐ |

## F. Rodage
- [ ] Fonctionnement continu pendant **24 h**, sans anomalie.

## Verdict
☐ **Conforme**, prête à l'expédition · ☐ **Non conforme** (détailler ci-dessous)

Remarques :

Signature : __________________ Date : ____________
