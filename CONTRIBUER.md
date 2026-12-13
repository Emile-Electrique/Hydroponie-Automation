# Contribuer au projet

Ce guide explique comment travailler à plusieurs sur le dépôt sans se marcher sur les pieds. Il s'adresse autant à quelqu'un qui découvre Git qu'aux habitués.

## 1. Premiers pas

1. Lire l'[entente entre collaborateurs](00_gestion_projet/equipe_et_roles.md#entente-entre-collaborateurs), puis demander l'accès en écriture à **Emile-Electrique**, administrateur du dépôt. Le dépôt étant public, on peut aussi contribuer sans accès, à partir d'un *fork*.
2. Cloner le dépôt :
   ```bash
   git clone https://github.com/Emile-Electrique/Hydroponie-Automation.git
   ```
3. Lire, dans l'ordre : le [README](README.md), la [section logicielle](05_logiciel/README.md), puis les [points ouverts](00_gestion_projet/points_ouverts.md). C'est souvent là qu'on trouve sa première tâche.

> Vous préférez ne pas utiliser Git en ligne de commande ? **GitHub Desktop** ou l'éditeur web de GitHub (touche `.` sur la page du dépôt) suffisent pour modifier un fichier texte et proposer le changement.

## 2. Où ranger quoi

| J'ai… | Je le mets dans… |
|---|---|
| Une nouvelle exigence ou un besoin client | `01_cahier_des_charges/README.md` |
| Un schéma, un PCB, un fichier KiCad | `03_electrique/` (sources KiCad **et** exports PDF) |
| Un modèle 3D, un STL, un plan de découpe | `04_mecanique/` |
| Du code | `05_logiciel/` |
| Une nouvelle pièce à acheter | une ligne dans la [BOM](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) |
| Un résultat de mesure ou de test | `07_tests/rapports/` (rapport) et `07_tests/donnees/` (données brutes) |
| Un reçu ou une dépense | `09_finances/` (voir [la marche à suivre](09_finances/README.md)) |
| Mes notes de la journée, des photos, un vlog, un compte rendu | `10_log/` |
| Une fiche technique (PDF) | `06_BOM/fiches_techniques/<composant>/` |
| Ce qui ne correspond plus à la machine | `archives/` |

**Règle pour le logiciel** : la [page du logiciel](05_logiciel/README.md) décrit le code tel qu'il est, jamais ce qu'on imagine. Quand on change le code, on met la page à jour dans la même Pull Request.

## 3. Façon de travailler avec Git

On garde la branche `main` **toujours propre** : ce qui s'y trouve doit refléter l'état réel de la machine.

1. Créer une branche par sujet :
   ```bash
   git switch -c bom/nouveaux-tubes
   ```
   Préfixes suggérés : `gestion/`, `electrique/`, `mecanique/`, `logiciel/`, `bom/`, `tests/`, `production/`, `finances/`, `log/`.
2. Faire des commits petits et clairs (voir ci-dessous).
3. Pousser la branche et ouvrir une **Pull Request** (PR) vers `main`. Le gabarit de PR s'affiche tout seul.
4. Une autre personne de l'équipe relit et approuve. Les entrées de log et les corrections de fautes peuvent aller directement dans `main`.

### Messages de commit

Format : `<domaine> : <ce qui change, à l'infinitif>`

```
bom : ajouter les clapets anti-retour
finances : enregistrer l'achat des pompes
log : entrée du 2026-12-20, étalonnage du pH
```

## 4. Conventions de nommage

- Noms de fichiers et de dossiers en **minuscules**, mots séparés par `_` (ou `-` dans le log), **sans accents, sans espaces**. Exception : les termes universels comme `BOM`.
- Dates au format **`AAAA-MM-JJ`** en tête de nom quand le document est daté : `2026-12-13_test-pompe-p1.md`.
- Identifiants :
  - Exigences : `EF-01` (fonctionnelle), `ENF-01` (non fonctionnelle), `C-01` (contrainte).
  - Tests : `TEST-01`.
  - Décisions : `DEC-001`.
  - Risques : `R-01`. Points ouverts : `PO-01`.
  - Pièces de la BOM : `CAT-nnn` (ex. `CAP-201`). Voir [la BOM](06_BOM/README.md).
  - Machines produites : numéro de série `SH-AAAA-nnn` (ex. `SH-2027-001`).
- Révisions de conception : lettres pour le matériel (`rév. A`, `rév. B`), versions sémantiques pour le logiciel (`v0.3.1`), étiquettes Git pour les révisions complètes de la machine (`machine-v1.0`).

## 5. Fichiers volumineux et formats

- **Vidéos** : jamais dans Git. Les publier sur YouTube (non répertorié si besoin) et ajouter le lien dans le [log](10_log/README.md).
- **Photos** : réduire à ~2 Mo maximum, et **retirer la position GPS** enregistrée par le téléphone.
- **CAO** : committer les fichiers sources *et* un export neutre (STEP pour la 3D, PDF pour les plans et les schémas), pour que tout le monde puisse les ouvrir sans le logiciel d'origine.
- Si les fichiers CAO deviennent nombreux ou lourds (> 50 Mo), passer à **Git LFS**. C'est une décision d'équipe à consigner dans le [registre des décisions](00_gestion_projet/registre_decisions.md).

## 6. Ce qu'on ne met jamais dans le dépôt

- **Mots de passe et secrets** : identifiants Wi-Fi, clés d'API, jetons. Les **sauvegardes de la mémoire de l'ESP32** (`.bin`) en contiennent : ne jamais les ajouter.
- **Données personnelles** des clients (adresse, téléphone, courriel) (le dépôt est public). Utiliser un identifiant client et garder les coordonnées ailleurs.
- **Informations bancaires** : masquer les numéros de carte et de compte sur les reçus avant de les numériser.

## 7. Licence des contributions

Le projet est sous [licence MIT](LICENSE). En proposant une contribution, on accepte qu'elle soit publiée sous cette licence, tout en **gardant ses droits d'auteur**. N'ajouter que du contenu dont on est l'auteur ou dont la licence le permet.

## 8. Documenter au fil de l'eau

Une règle simple : **si ce n'est pas dans le dépôt, ça n'existe pas.** Une décision prise de vive voix va dans le [registre des décisions](00_gestion_projet/registre_decisions.md). Une mesure faite sur le banc va dans [07_tests](07_tests/README.md). Une journée de travail mérite trois lignes dans le [log](10_log/README.md).
