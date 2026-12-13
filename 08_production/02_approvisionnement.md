# Étape 2 : approvisionnement

**Entrée** : fiche de commande validée. **Sortie** : toutes les pièces de la machine reçues, contrôlées et rangées ensemble.

## 1. Préparer la liste d'achat
1. Ouvrir la [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) et indiquer le **nombre de machines** dans l'onglet Résumé. Régler d'abord tout ce qui figure dans *Pièces à traiter* (liens morts, ruptures, prix manquants).
2. Retirer les lignes « Hors machine » et les options non commandées ; ajouter les options choisies.
3. Vérifier le **stock** existant (colonne *Destination* = `Stock` dans le [registre des dépenses](../09_finances/registre_depenses.csv)).
4. Calculer les quantités manquantes et ajouter une marge sur la petite quincaillerie.

## 2. Commander
Ordre conseillé, du délai le plus long au plus court (pièces de la V1, à adapter). Voir aussi les [fournisseurs](fournisseurs.csv).

| Priorité | Pièces | Fournisseur habituel | Délai typique |
|:-:|---|---|---|
| 1 | Carte de contrôle (PCB et assemblage) | JLCPCB | 1 à 3 semaines |
| 2 | Transmetteur de pH, pompes péristaltiques | AliExpress / Kamoer | 2 à 6 semaines |
| 3 | Capteur d'OD | Atlas Scientific | 1 à 2 semaines |
| 4 | Connecteurs Phoenix, embase C14, fusibles | Digi-Key / Mouser | 2 à 5 jours |
| 5 | Alimentation, relais, écran, câblage | Amazon | 1 à 3 jours |
| 6 | Bois, vis, filament | Local | Immédiat |

Pour chaque commande : ajouter une ligne au registre des dépenses, avec le numéro de série de la machine dans *Destination*.

## 3. Réception et contrôle
Pour chaque colis :
- [ ] Le contenu correspond au bon de commande (quantité et référence).
- [ ] Aucun dommage visible.
- [ ] Contrôle rapide des pièces critiques : tension indiquée sur l'étiquette du transmetteur de pH (PO-11), modèle et tension des pompes, marquage des relais statiques.
- [ ] Pièces rangées dans un bac étiqueté `SH-AAAA-nnn`.
- [ ] Numéros de lot ou de série des pièces critiques notés dans la nomenclature telle que construite.

## 4. Pièces non conformes
Noter le problème dans le dossier de la machine, contacter le fournisseur, et ajouter un point dans les [points ouverts](../00_gestion_projet/points_ouverts.md) si le problème peut se reproduire (par exemple, une référence à changer dans la nomenclature).
