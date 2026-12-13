# Coût de revient et prix de vente

Le **coût de revient** est ce que coûte réellement une machine livrée. Le **prix de vente** s'en déduit, en ajoutant une marge. Ce document fixe la méthode, pour que le calcul soit refait de la même façon à chaque révision de la nomenclature.

## 1. Les composantes du coût d'une machine

| # | Composante | Comment la calculer | Source |
|:-:|---|---|---|
| 1 | **Matières** | Σ (quantité × prix unitaire) des lignes de la nomenclature, hors « Option » et « Hors machine » | Total de la [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit), onglet Résumé |
| 2 | **Carte de contrôle** | Prix de la commande ÷ nombre de cartes, plus les pièces montées à la main | Nomenclature de la carte ([exemple de la V1](../machine_v1/06_nomenclature/nomenclature_carte_controle.csv)) |
| 3 | **Frais d'approvisionnement** | Livraison, douanes et courtage, répartis sur les machines de la commande | Registre des dépenses |
| 4 | **Main-d'œuvre d'assemblage** | Heures d'assemblage × taux horaire | Temps mesuré avec la [procédure d'assemblage](../08_production/03_assemblage.md) |
| 5 | **Essais et mise en service** | Heures d'essai final × taux horaire, plus les consommables d'étalonnage | [Fiche d'essai final](../08_production/04_essai_final.md) |
| 6 | **Emballage** | Boîte, calage, étiquettes | |
| 7 | **Provision pour garantie** | Pourcentage du coût (1 à 6), selon le taux de retour estimé | |
| 8 | **Frais généraux amortis** | (Outillage + certification + logiciels + frais juridiques) ÷ nombre de machines prévues | Registre des dépenses, catégories Outillage et Services |

> Les dépenses de **développement** (prototypes, essais destructifs, pièces achetées « pour voir ») ne font pas partie du coût d'une machine. L'équipe peut toutefois décider de les récupérer en partie en les amortissant sur un nombre de ventes prévu : c'est la ligne 8.

## 2. Gabarit de calcul

| # | Composante | Montant (CAD) |
|:-:|---|--:|
| 1 | Matières | |
| 2 | Carte de contrôle | |
| 3 | Frais d'approvisionnement | |
| 4 | Main-d'œuvre d'assemblage : ___ h × ___ $/h | |
| 5 | Essais et mise en service : ___ h × ___ $/h | |
| 6 | Emballage | |
| 7 | Provision pour garantie : ___ % de (1 à 6) | |
| 8 | Frais généraux amortis : ___ $ ÷ ___ machines | |
| | **Coût de revient** | |
| | Marge visée : ___ % | |
| | **Prix de vente hors taxes** = coût de revient ÷ (1 − marge) | |
| | Expédition (refacturée au client, au coût réel) | |

**Marge et majoration ne sont pas la même chose.** Avec un coût de 1 000 $ et une marge visée de 30 %, le prix est 1 000 ÷ (1 − 0,30) = 1 428,57 $ : la marge représente 30 % du prix. Une majoration de 30 % (1 000 × 1,30 = 1 300 $) ne donne qu'une marge de 23 %.

## 3. Historique des calculs

À chaque calcul, ajouter une ligne : on suit ainsi l'évolution du coût au fil des révisions.

| Date | Révision de la machine | Coût de revient (CAD) | Prix de vente HT (CAD) | Remarques |
|---|---|--:|--:|---|
| | | | | |

## 4. Points à décider en équipe
- Taux horaire retenu pour la main-d'œuvre (et s'il diffère du taux utilisé pour valoriser les apports en temps).
- Nombre de machines sur lequel amortir les frais généraux.
- Ce qui est inclus dans le prix : capteurs, pompe submersible, consommables de mise en service, installation sur place ?
- Durée et conditions de la garantie.
