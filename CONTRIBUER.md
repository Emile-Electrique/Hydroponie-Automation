# Contribuer au projet

Ce guide explique comment travailler à plusieurs sur le dépôt sans se marcher sur les pieds. Il s'adresse autant à quelqu'un qui découvre Git qu'aux habitués.

## 1. Premiers pas

1. Lire l'[entente entre collaborateurs](00_gestion_projet/equipe_et_roles.md#entente-entre-collaborateurs), puis demander l'accès en écriture à **Emile-Electrique**, administrateur du dépôt. Le dépôt étant public, on peut aussi contribuer sans accès, à partir d'un *fork*.
2. Cloner le dépôt :
   ```bash
   git clone https://github.com/Emile-Electrique/Hydroponie-Automation.git
   ```
3. Lire, dans l'ordre : le [README](README.md), la page de la [machine V2](machine_v2/README.md), puis les [points ouverts](00_gestion_projet/points_ouverts.md). C'est souvent là qu'on trouve sa première tâche.

> Vous préférez ne pas utiliser Git en ligne de commande ? **GitHub Desktop** ou l'éditeur web de GitHub (touche `.` sur la page du dépôt) suffisent pour modifier un fichier texte et proposer le changement.

## 2. Où ranger quoi

**D'abord, choisir la version de la machine.** Par défaut, on travaille dans `machine_v2/`. On modifie `machine_v1/` seulement pour corriger ou compléter ce qui concerne la V1. Pour reprendre un élément de la V1, on le **copie** dans la V2 : on ne le déplace pas.

| J'ai… | Je le mets dans… |
|---|---|
| Une nouvelle exigence ou un besoin client | `machine_v2/01_cahier_des_charges/README.md` (nouvel identifiant `EF-xx` ou `ENF-xx`) |
| Un schéma, un PCB, un fichier KiCad | `machine_v2/03_electrique/` (sources KiCad **et** exports PDF) |
| Un modèle 3D, un STL, un plan de découpe | `machine_v2/04_mecanique/` |
| Du code | `machine_v2/05_logiciel/` |
| Une nouvelle pièce à acheter | une ligne dans la [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) |
| Un résultat de mesure ou d'essai | `machine_v2/07_essais/rapports/` (rapport) et `machine_v2/07_essais/donnees/` (données brutes) |
| Un reçu ou une dépense | `09_finances/` (voir [la marche à suivre](09_finances/README.md)) |
| Mes notes de la journée, des photos, un vlog | `machine_v2/log/` (ou `machine_v1/log/`) |
| Un compte rendu de rencontre, une nouvelle du projet | `10_journal/` |
| Une fiche technique (PDF) | `11_references/fiches_techniques/<composant>/` |
| Une ancienne version qu'on ne veut pas perdre | `archives/` |

## 3. Façon de travailler avec Git

On garde la branche `main` **toujours propre** : ce qui s'y trouve doit refléter l'état réel de la machine.

1. Créer une branche par sujet :
   ```bash
   git switch -c nomenclature/instruments-v2
   ```
   Préfixes suggérés : `gestion/`, `electrique/`, `mecanique/`, `logiciel/`, `nomenclature/`, `essais/`, `production/`, `finances/`, `journal/`.
2. Faire des commits petits et clairs (voir ci-dessous).
3. Pousser la branche et ouvrir une **Pull Request** (PR) vers `main`. Le gabarit de PR s'affiche tout seul.
4. Une autre personne de l'équipe relit et approuve. Les entrées de journal et les corrections de fautes peuvent aller directement dans `main`.

### Messages de commit

Format : `<domaine> : <ce qui change, à l'infinitif>`

```
nomenclature : ajouter le nouveau capteur de pH (V2)
finances : enregistrer l'achat des pompes Kamoer
journal : entrée du 2026-12-20, essai d'étalonnage du pH
```

## 4. Conventions de nommage

- Noms de fichiers et de dossiers en **minuscules**, mots séparés par `_` (ou `-` dans le journal), **sans accents, sans espaces**.
- Dates au format **`AAAA-MM-JJ`** en tête de nom quand le document est daté : `2026-12-13_essai-pompe-p1.md`.
- Identifiants :
  - Exigences : `EF-01` (fonctionnelle), `ENF-01` (non fonctionnelle), `C-01` (contrainte).
  - Essais : `ESS-01`.
  - Décisions : `DEC-001`.
  - Risques : `R-01`. Points ouverts : `PO-01`.
  - Pièces de la nomenclature : `CAT-nnn` (ex. `CAP-001`). Voir [la nomenclature](machine_v2/06_nomenclature/README.md).
  - Machines produites : numéro de série `SH-AAAA-nnn` (ex. `SH-2027-001`).
- Révisions de conception : lettres pour le matériel (`rév. A`, `rév. B`), versions sémantiques pour le logiciel (`v0.3.1`), étiquettes Git pour les révisions complètes de la machine (`machine-v2.0`).

## 5. Fichiers volumineux et formats

- **Vidéos** : jamais dans Git. Les publier sur YouTube (non répertorié si besoin) et ajouter le lien dans le [log de la machine](machine_v2/log/README.md).
- **Photos** : réduire à ~2 Mo maximum quand c'est possible avant de les ajouter.
- **CAO** : committer les fichiers sources *et* un export neutre (STEP pour la 3D, PDF pour les plans et les schémas), pour que tout le monde puisse les ouvrir sans le logiciel d'origine.
- Si les fichiers CAO deviennent nombreux ou lourds (> 50 Mo), passer à **Git LFS**. C'est une décision d'équipe à consigner dans le [registre des décisions](00_gestion_projet/registre_decisions.md).

## 6. Ce qu'on ne met jamais dans le dépôt

- **Mots de passe et secrets** : identifiants Wi-Fi, clés d'API, jetons. Dans le micrologiciel, ils vont dans un fichier `secrets.h` exclu par le `.gitignore`, avec un `secrets.exemple.h` versionné.
- **Données personnelles** des clients (adresse, téléphone, courriel) (le dépôt est public). Utiliser un identifiant client et garder les coordonnées ailleurs.
- **Informations bancaires** : masquer les numéros de carte et de compte sur les reçus avant de les numériser.

## 7. Licence des contributions

Le projet est sous [licence MIT](LICENSE). En proposant une contribution, on accepte qu'elle soit publiée sous cette licence, tout en **gardant ses droits d'auteur**. N'ajouter que du contenu dont on est l'auteur ou dont la licence le permet.

## 8. Documenter au fil de l'eau

Une règle simple : **si ce n'est pas dans le dépôt, ça n'existe pas.** Une décision prise de vive voix va dans le [registre des décisions](00_gestion_projet/registre_decisions.md). Une mesure faite sur le banc va dans [07_essais](machine_v2/07_essais/README.md). Une journée de travail mérite trois lignes dans le [log de la machine](machine_v2/log/README.md).
