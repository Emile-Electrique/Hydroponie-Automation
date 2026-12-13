# Révisions de la machine

Une **révision de la machine** est une combinaison figée de tout ce qui la définit. Deux machines de la même révision sont identiques.

| Élément | Exemple |
|---|---|
| Révision de la carte de contrôle | rév. _ |
| Version du micrologiciel | v1.0.0 |
| Version du serveur | v1.0.0 |
| Nomenclature | `machine_v2/06_nomenclature/` au commit de l'étiquette |
| Boîtier | Fichiers de `machine_v2/04_mecanique/` au commit de l'étiquette |
| Documentation client | Manuel v1.0 |

## Figer une révision
1. Vérifier qu'il ne reste aucun point ouvert bloquant (🔴) et aucune ligne « À confirmer » ou « À choisir » dans la nomenclature.
2. Remplir le tableau ci-dessous.
3. Créer une étiquette Git annotée :
   ```bash
   git tag -a machine-v2.0 -m "Machine v2.0 : micrologiciel v2.0.0"
   git push origin machine-v2.0
   ```
4. Créer une *Release* GitHub sur cette étiquette, en y joignant un zip des fichiers de fabrication (Gerber, nomenclature, STL, PDF des schémas).
5. Ajouter une entrée dans le [CHANGELOG](../../CHANGELOG.md).

## Révisions publiées

| Révision | Date | Carte | Micrologiciel | Serveur | Étiquette Git | Remarques |
|---|---|---|---|---|---|---|
| V1 (prototype) | 2026-05 | rév. A | non versionné | non versionné | — | Développement, non vendable |
