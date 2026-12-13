# Étape 4 : fiche d'essai final

> Copier cette fiche dans `dossiers_machines/SH-AAAA-nnn/04_essai_final.md`. **Tous** les points doivent être conformes avant l'expédition. En cas d'échec : corriger, puis refaire l'essai concerné **et** les essais de sécurité.

| | |
|---|---|
| Numéro de série | SH-AAAA-nnn |
| Date | AAAA-MM-JJ |
| Testé par | |
| Révision de la carte / version du micrologiciel | rév. _ / v_._._ |

## A. Sécurité électrique (ESS-01) : machine débranchée

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| A1 | Continuité de la terre : broche de terre de C14 vers chaque partie métallique accessible | < 0,1 Ω *(à valider)* | | ☐ |
| A2 | Isolement phase et neutre par rapport à la terre | Aucune continuité (> 10 MΩ au multimètre) | | ☐ |
| A3 | Fusible présent, calibre conforme | Calibre : ___ A | | ☐ |
| A4 | Aucun conducteur sous tension accessible, bornes protégées | Inspection | | ☐ |
| A5 | Fluides séparés du compartiment secteur | Inspection | | ☐ |

## B. Démarrage et état sûr (ESS-02)

| # | Vérification | Critère | OK |
|:-:|---|---|:-:|
| B1 | Mise sous tension | Écran allumé, ESP32 démarré, version affichée | ☐ |
| B2 | État des sorties au démarrage | Toutes les pompes, les relais et le ventilateur à l'arrêt | ☐ |
| B3 | Bouton de réinitialisation de l'ESP32 | Aucune sortie ne s'active pendant le redémarrage | ☐ |
| B4 | Coupure secteur de 10 s, puis retour | Redémarrage dans l'état sûr, reprise des horaires | ☐ |

## C. Fonctions

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| C1 | Tension 12 V à J9 | 11,8 à 12,6 V | | ☐ |
| C2 | Pompes P1 à P4 : commande individuelle | Seule la pompe commandée tourne | | ☐ |
| C3 | Dose de 10,00 s sur chaque pompe | Volume conforme à l'étalonnage ±5 % | | ☐ |
| C4 | Temps cumulé et remise à zéro | Cohérents avec les doses envoyées | | ☐ |
| C5 | Interverrouillage pH+ / pH− | Commande simultanée refusée | | ☐ |
| C6 | Ventilateur | Tourne sur commande | | ☐ |
| C7 | Sortie de circulation | Pompe submersible (ou lampe témoin) commandée | | ☐ |
| C8 | Sorties d'éclairage 1 et 2 | Commandées indépendamment ; horaire de test respecté | | ☐ |
| C9 | Arrêt général | Toutes les sorties coupées immédiatement | | ☐ |

## D. Mesures

| # | Vérification | Critère | Mesure | OK |
|:-:|---|---|---|:-:|
| D1 | pH dans le tampon 6,86 | ±0,1 pH | | ☐ |
| D2 | pH dans le tampon 4,00 | ±0,1 pH | | ☐ |
| D3 | Concordance entre le pH de la machine et l'afficheur du transmetteur, s'il y en a un | ±0,05 pH | | ☐ |
| D4 | CE dans la solution étalon | ±5 % | | ☐ |
| D5 | Température de l'eau comparée à un thermomètre de référence | ±0,5 °C | | ☐ |
| D6 | OD dans l'air (étalonnage à 100 % de saturation) | Lecture stable | | ☐ |
| D7 | Débrancher la sonde de pH (boucle ouverte) | Mesure signalée invalide | | ☐ |

## E. Communication et interface

| # | Vérification | Critère | OK |
|:-:|---|---|:-:|
| E1 | Connexion au Wi-Fi et au serveur | Télémétrie reçue | ☐ |
| E2 | Commande invalide (durée hors limite) | Rejetée | ☐ |
| E3 | Coupure du Wi-Fi pendant 2 min | Aucune dose lancée ; reconnexion automatique | ☐ |
| E4 | Interface web | Mesures en direct, graphiques, commandes fonctionnels | ☐ |

## F. Rodage
- [ ] Fonctionnement continu pendant **24 h** avec journalisation, sans anomalie.

## Verdict
☐ **Conforme**, prête à l'expédition · ☐ **Non conforme** (détailler ci-dessous)

Remarques :

Signature : __________________ Date : ____________
