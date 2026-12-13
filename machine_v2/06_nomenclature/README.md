# V2 · 06 · Nomenclature (BOM)

[`nomenclature_machine.csv`](nomenclature_machine.csv) est prêt, mais **ne contient encore aucune pièce**. Les colonnes, les identifiants et les statuts sont les mêmes qu'en V1 : voir les [règles de la nomenclature](../../machine_v1/06_nomenclature/README.md). Les [fournisseurs](../../08_production/fournisseurs.csv) sont communs aux deux versions.

## Par où commencer
1. **Saisir les nouveaux instruments déjà commandés** (PO-18) : fabricant, référence, fournisseur, prix, date. Statut : « À confirmer » tant qu'ils ne sont pas qualifiés par l'essai ESS-16.
2. Ajouter leur fiche technique dans [`11_references/fiches_techniques/`](../../11_references/README.md).
3. Enregistrer l'achat dans le [registre des dépenses](../../09_finances/registre_depenses.csv), avec la destination `V2`.
4. Copier depuis la [nomenclature de la V1](../../machine_v1/06_nomenclature/nomenclature_machine.csv) les lignes des pièces reprises.

## Identifiants
Une pièce **identique** à celle de la V1 garde son identifiant. Une pièce **différente** prend un nouveau numéro, même si elle remplit la même fonction. Exemple : le nouveau capteur de pH ne peut pas s'appeler `CAP-001`. Les nouveaux numéros de la V2 commencent à **201** (`CAP-201`, `ELE-201`…), pour qu'aucun numéro ne désigne deux pièces.
