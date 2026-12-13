# 2026-12-13 : restructuration du dépôt

**Auteur(s)** : équipe · **Domaines** : gestion, documentation

## Objectif
Faire du dépôt GitHub la **référence unique** du projet, pour collaborer entre amis et, plus tard, fabriquer des machines sur commande.

## Ce qui a été fait
- Nouvelle arborescence en français, numérotée selon le déroulement d'un projet d'ingénierie (besoin → architecture → conception → nomenclature → essais → production), avec les finances et le journal dans le même dépôt.
- Contenu de l'ancien README anglais traduit et réparti dans les sections concernées.
- Fichiers existants déplacés (historique Git conservé) et renommés sans espaces.
- Dossiers hérités du dépôt de la lampe retirés : c'est un projet complètement différent.
- Nouveaux documents : cahier des charges, tableau des entrées/sorties, nomenclature commandable, finances, processus de production, procédures d'étalonnage, registres de gestion.

## Observations
La comparaison systématique entre l'ancien README, le schéma, la nomenclature de fabrication, les diagrammes et les photos a mis au jour **17 points ouverts**. Les plus importants :
- le code et les sources KiCad absents du dépôt (PO-01) ;
- l'affectation des GPIO des pompes et des relais à confirmer (PO-02, PO-04) ;
- quatre capteurs pour trois entrées analogiques, et une résistance R14 incompatible avec une sonde DS18B20 sur A2 (PO-05, PO-06).

## Mise à jour du même jour
Les sections techniques ont ensuite été séparées entre `machine_v1` et `machine_v2` : voir [passage à la V2](../machine_v2/log/2026-12-13_passage-a-la-v2.md).

## Prochaines étapes
- [ ] Chaque membre ajoute sa ligne dans [équipe et rôles](../00_gestion_projet/equipe_et_roles.md).
- [ ] Versionner le micrologiciel, le serveur et les sources KiCad.
- [ ] Vérifier sur la machine les points PO-02 à PO-06.
- [ ] Saisir les dépenses passées dans le [registre des dépenses](../09_finances/registre_depenses.csv).
- [x] Poser les principes de l'entente entre collaborateurs (les 4 points ambigus sont aussi réglés).
