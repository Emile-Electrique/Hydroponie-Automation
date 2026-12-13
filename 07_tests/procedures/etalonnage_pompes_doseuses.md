# Procédure : étalonnage des pompes doseuses (TEST-08)

**But** : mesurer le **débit réel** de chaque pompe. Le programme s'en sert pour convertir un volume en durée, et refuse de doser sans lui.

> **Avant tout** : vérifier quelle borne de la carte commande chaque pompe. Les numéros du programme ne suivent pas ceux de la carte ([tableau](../../03_electrique/carte_de_controle/README.md#connecteurs)).

## Matériel
- Éprouvette graduée de 10 ou 25 mL, ou **balance** à 0,01 g (plus précise : 1 g d'eau ≈ 1 mL à 20 °C).
- Eau du robinet, ou le fluide réel (la viscosité influence le débit).
- La page web de la machine, qui démarre, chronomètre et arrête la pompe.
- Fiche de résultats (tableau ci-dessous).

## Mode opératoire

1. Relier la pompe à son flacon : *Nutriments → Réglages → Flacon*.
2. Placer la sortie du tube dans le récipient de mesure, à la **même hauteur** que le point d'injection réel. Rien ne doit aller dans le réservoir.
3. Ouvrir *Nutriments → Étalonner*, puis **Amorcer** jusqu'à ce que le tube soit plein et sans bulles.
4. **Démarrer la mesure** (10 s proposées). La machine arrête la pompe toute seule.
5. Lire le volume recueilli et le saisir. Le programme calcule le débit : volume ÷ durée mesurée.
6. Répéter **5 fois** et garder la moyenne.
7. Trouver la **plus petite impulsion fiable**, avec des durées de plus en plus courtes, et l'entrer dans *Dosage et limites*. La mesure guidée descend à 1 s ; en dessous, utiliser de petites injections manuelles. Sans cette valeur, le programme refuse de doser.
8. Recommencer pour les 4 pompes.

Les doses courtes livrent souvent moins que prévu, à cause du démarrage du moteur et de l'élasticité du tube. C'est pourquoi l'étape 7 compte.

## Résultats

| Pompe | Fluide | Débit (mL/s) | Écart-type | Plus petite impulsion fiable (ms) | Date | Rapport |
|---|---|--:|--:|--:|---|---|
| P1 | | | | | | |
| P2 | | | | | | |
| P3 | | | | | | |
| P4 | | | | | | |

## Critère d'acceptation (à valider)
Écart-type inférieur à 5 % du débit moyen, pour des doses de 1 s et plus.

## Après l'étalonnage
Refaire l'étalonnage après chaque changement de tube, de fluide ou de hauteur d'aspiration.
