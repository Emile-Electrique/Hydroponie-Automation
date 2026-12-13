# Procédure : étalonnage des pompes doseuses (ESS-08)

**But** : établir, pour chaque pompe, la relation entre la durée d'activation et le volume réellement délivré, afin que le logiciel puisse convertir une dose en millilitres.

## Matériel
- Éprouvette graduée de 10 ou 25 mL, ou **balance** à 0,01 g (plus précise : 1 g d'eau ≈ 1 mL à 20 °C).
- Eau du robinet, ou le fluide réel (la viscosité influence le débit).
- Chronométrage : la commande de dose de la machine elle-même.
- Fiche de résultats (tableau ci-dessous).

## Mode opératoire
1. **Amorcer** la ligne : faire tourner la pompe jusqu'à ce que le tube soit plein et sans bulles.
2. Placer la sortie du tube dans le récipient de mesure, à la **même hauteur** que le point d'injection réel.
3. Lancer une dose d'une durée connue (ex. 10,00 s).
4. Mesurer le volume ou la masse délivrée.
5. Répéter **5 fois** pour la même durée.
6. Recommencer pour plusieurs durées : 0,5 s, 1 s, 2 s, 5 s, 10 s, 30 s.
7. Répéter pour chacune des 4 pompes.

## Calcul
Pour chaque durée *t* : moyenne du volume *V̄*, écart-type *s*, coefficient de variation *s / V̄*.

Modèle de premier ordre : **V = Q × t**, où *Q* est le débit (mL/s).

Les doses courtes sont souvent inférieures à ce que prévoit le modèle : démarrage du moteur, élasticité du tube, clapets. Si c'est le cas, utiliser un modèle avec décalage, **V = Q × (t − t₀)**, obtenu par régression linéaire sur l'ensemble des points.

## Résultats

| Pompe | Fluide | Q (mL/s) | t₀ (s) | R² | CV à 1 s | Date | Rapport |
|---|---|--:|--:|--:|--:|---|---|
| P1 | | | | | | | |
| P2 | | | | | | | |
| P3 | | | | | | | |
| P4 | | | | | | | |

## Critères d'acceptation (à valider)
- Répétabilité : coefficient de variation ≤ 5 % pour les doses de 1 s et plus.
- Linéarité : R² ≥ 0,99 sur la plage de 1 à 30 s.

## Après l'étalonnage
- Entrer *Q* et *t₀* dans la configuration du serveur ; noter la date.
- Remettre à zéro le temps cumulé de la pompe si le tube a été changé.
- Refaire l'étalonnage après chaque **changement de tube**, de fluide ou de hauteur d'aspiration.
