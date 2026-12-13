# 2026-12-13 : restructuration du dépôt

**Auteur(s)** : équipe · **Domaines** : gestion, documentation

## Objectif
Faire du dépôt GitHub la **référence unique** du projet, pour collaborer entre amis et, plus tard, fabriquer des machines sur commande.

## Ce qui a été fait
- Nouvelle arborescence en français, numérotée selon le déroulement du projet, avec les finances et le log dans le même dépôt.
- Contenu de l'ancien README anglais traduit et réparti dans les sections concernées.
- Fichiers déplacés en gardant leur historique Git, et renommés sans espaces.
- Dossiers hérités du dépôt de la lampe retirés : c'est un projet complètement différent.

## Correction du même jour
La première structure séparait le dépôt en deux versions de la machine, et sa section « architecture » décrivait un système imaginé. Les deux ont été retirées (DEC-013) :
- il n'y a plus qu'**un seul projet actif**, et le premier prototype est dans les [archives](../archives/README.md) ;
- la [section logicielle](../05_logiciel/README.md) est maintenant écrite **à partir du code** qui tourne dans la machine.

La lecture du code a montré que les numéros de pompe du programme ne suivent pas ceux de la carte (PO-02).

## Prochaines étapes
- [ ] Chaque membre ajoute sa ligne dans [équipe et rôles](../00_gestion_projet/equipe_et_roles.md).
- [x] Ajouter le code [`hydro-node`](../05_logiciel/README.md) au dépôt.
- [ ] Ajouter les sources KiCad (PO-01).
- [ ] Vérifier les bornes des pompes sur la machine (PO-02).
- [ ] Saisir les dépenses passées dans le [registre des dépenses](../09_finances/registre_depenses.csv).
