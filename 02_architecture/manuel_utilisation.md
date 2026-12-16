# Manuel d'utilisation

Comment installer, régler et utiliser la machine au quotidien. Aucune connaissance en électronique ou en programmation n'est nécessaire. Pour le fonctionnement interne, voir l'[architecture du système](README.md).

> ⚠️ **Machine en développement.** Au 2026-11-21, les pompes et les relais n'avaient pas encore été testés avec ce programme. Faire les premiers essais **avec de l'eau seulement**, en restant à côté de la machine.

*Les images viennent du simulateur : les valeurs affichées sont fictives.*

**Dans ce manuel**
1. [Sécurité](#1-sécurité)
2. [Se connecter à la machine](#2-se-connecter-à-la-machine)
3. [Faire le tour de la page](#3-faire-le-tour-de-la-page)
4. [Première mise en service](#4-première-mise-en-service)
5. [Démarrer une culture](#5-démarrer-une-culture)
6. [Au quotidien](#6-au-quotidien)
7. [Après une coupure de courant](#7-après-une-coupure-de-courant)
8. [Entretien](#8-entretien)
9. [Messages et dépannage](#9-messages-et-dépannage)

---

## 1. Sécurité

- **Eau et électricité** : brancher la machine sur une prise protégée par un **disjoncteur différentiel (DDFT)**. La garder au-dessus du niveau de l'eau et à l'abri des éclaboussures.
- **Couper l'alimentation** avant de toucher aux fils ou à une pompe. Arrêter une pompe dans la page ne suffit pas : ses bornes restent sous tension.
- **Les correcteurs de pH sont corrosifs.** Porter des gants et des lunettes. Ne jamais mélanger pH+ et pH−.
- **Nutriments A et B** : ne jamais les mélanger concentrés. Toujours les diluer dans l'eau, l'un après l'autre.
- **Réseau** : la page web n'a pas de mot de passe. Toute personne sur le même Wi-Fi peut faire fonctionner les pompes. Utiliser un réseau protégé.

**Pour tout arrêter :** appuyer sur **Arrêter** coupe les pompes doseuses, mais pas la circulation ni les lumières. En cas de danger, **débrancher la machine**.

---

## 2. Se connecter à la machine

### La première fois

1. Brancher la machine et attendre quelques secondes.
2. Sur un téléphone ou un ordinateur, ouvrir la liste des réseaux Wi-Fi et choisir **`HYDRO-XXXX`** (ou le nom qu'on lui a donné).
3. Entrer le mot de passe fourni par la personne qui a assemblé la machine.
4. La page s'ouvre d'elle-même sur beaucoup de téléphones. Sinon, ouvrir un navigateur et taper **`http://192.168.4.1/`**.

### Changer tout de suite le mot de passe de la machine

*Connectivité → ⚙ Réseau → Point d'accès → Nouveau mot de passe* (8 à 16 caractères), puis **Enregistrer**. Deux secondes plus tard, la machine coupe la connexion : s'y reconnecter avec le nouveau mot de passe.

> Ne pas sauter cette étape : le mot de passe d'origine peut être retrouvé par quelqu'un qui connaît le code public.

### Relier la machine au Wi-Fi du local

1. *Connectivité → ⚙ Réseau → Wi-Fi*.
2. Choisir le réseau dans la liste, entrer son mot de passe, puis **Connecter**.
3. La machine essaie pendant 20 secondes. Si ça échoue, elle dit pourquoi et garde l'ancien réseau.
4. La page donne la **nouvelle adresse**. Reconnecter le téléphone au Wi-Fi du local, puis ouvrir cette adresse.

Si le Wi-Fi du local tombe, le réseau de la machine revient après 10 secondes.

<p align="center"><img src="../05_logiciel/hydro-node/docs/screenshots/ui-rev2/06-1366-reseau-wifi.jpg" alt="Fenêtre Réseau : choix d'un réseau Wi-Fi" width="80%"></p>

---

## 3. Faire le tour de la page

<p align="center"><img src="images/tableau_de_bord.jpg" alt="Tableau de bord de la machine" width="90%"></p>

**Le bandeau du haut** est toujours visible. Il montre, de gauche à droite : le nom de la machine, son état (*Arrêt* ou *En marche*), la recette, la phase, la proportion A:B, l'âge de la session, les boucles choisies, puis les boutons **Départ** et **Arrêter**. Si quelque chose empêche de doser, la raison s'affiche juste en dessous.

| Onglet | On y va pour… |
|---|---|
| **Tableau de bord** | Voir les mesures et le graphique, choisir ce que la machine corrige |
| **Nutriments** | Gérer les 4 flacons et leurs pompes |
| **Éclairage** | Régler les deux lumières |
| **Réservoir** | Indiquer le volume d'eau, démarrer la circulation |
| **Capteur PHEC** | Voir l'état du capteur et l'étalonner |
| **Connectivité** | Wi-Fi, heure, nom de la machine |

Le symbole **⚙** ouvre toujours les réglages de l'élément à côté. Dans la page, **EC** veut dire conductivité.

**Le graphique** montre au plus la dernière heure. Il repart de zéro quand on recharge la page. La machine n'enregistre pas l'historique : noter les valeurs importantes.

---

## 4. Première mise en service

À faire une fois, **dans cet ordre**, avec de **l'eau** dans les flacons. L'onglet *Nutriments* affiche en haut une ligne **Mise en service** : elle dit ce qui manque encore, et un bouton mène au bon réglage.

### Étape 1 : régler l'heure

Les lumières et les phases de la recette en ont besoin.

1. *Connectivité → ⚙ Horloge → Heure*.
2. Vérifier le **fuseau horaire**.
3. Si la machine a accès à Internet, inscrire un **serveur de temps**, par exemple `pool.ntp.org`. Sinon, choisir **Utiliser l'heure de cet appareil**.

> Sans serveur de temps ni module horloge, **l'heure est perdue à chaque coupure de courant**, et les lumières à l'horaire restent éteintes jusqu'à ce qu'on la règle.

### Étape 2 : confirmer l'électrode de conductivité

1. Lire la **constante K** sur l'étiquette de l'électrode (K = 1,0 sur les machines actuelles).
2. *Capteur PHEC → Mesures → Modifier le profil…*, puis choisir cette valeur.

Tant que ce n'est pas fait, la conductivité ne s'affiche pas. Avec K = 1, la machine mesure jusqu'à 2,000 mS/cm.

### Étape 3 : étalonner le capteur

Étalonner, c'est comparer l'appareil à une solution connue. Sans étalonnage, les valeurs peuvent être fausses.

**Le pH** : il faut les solutions **4,00**, **6,86** et **9,18**. Les solutions 7,00 et 10,01, courantes en magasin, **ne fonctionnent pas** avec ce capteur.

1. Avant la toute première utilisation, tremper l'électrode de pH une journée dans l'eau.
2. *Capteur PHEC → Étalonnage → Étalonner le pH…*, puis **Commencer**.
3. Rincer l'électrode à l'eau distillée et la plonger dans la solution **4,00**.
4. Attendre la mention **Stable** (au moins 20 secondes), puis **Envoyer la commande pH 4,00**.
5. Faire la même chose avec **6,86**, puis **9,18**.
6. Rincer les électrodes, les remettre dans le réservoir, puis **Terminer…**

**La conductivité** : il faut une solution de **1408 µS/cm** exactement (pour K = 1). Celle de 1413 µS/cm, plus courante, ne la remplace pas.

1. Tremper l'électrode au moins une heure dans l'eau du robinet, puis la rincer à l'eau distillée. Avant la première utilisation : une journée.
2. **Étalonner l'EC…**, puis **Commencer**.
3. Plonger l'électrode dans la solution, agiter doucement, puis appuyer sur **Électrode immergée dans l'étalon**.
4. Attendre une minute et la mention **Stable**, puis **Envoyer la commande EC**.
5. Remettre les électrodes dans le réservoir, puis **Terminer…**

<p align="center"><img src="images/etalonnage_ph.jpg" alt="Étalonnage du pH en cours" width="80%"></p>

Tout dosage est bloqué pendant l'étalonnage.

### Étape 4 : identifier chaque pompe

Les numéros du programme **ne correspondent pas** à ceux imprimés sur la carte. Il faut donc vérifier quelle pompe répond à quel numéro.

1. *Nutriments → Réglages* sur le premier flacon, section **Flacon** : choisir la **pompe reliée** et son **rôle** (nutriment A, nutriment B, pH+ ou pH−), puis **Enregistrer**.
2. Dans la section **Étalonnage**, mettre la sortie du tube dans un verre et appuyer sur **Amorcer**.
3. Regarder **quelle pompe tourne vraiment**. Si ce n'est pas la bonne, changer la pompe reliée.
4. Coller une étiquette sur la pompe et sur son tube.
5. Recommencer pour les trois autres.

### Étape 5 : mesurer le débit de chaque pompe

<p align="center"><img src="images/etalonnage_pompe.jpg" alt="Mesure guidée du débit d'une pompe" width="80%"></p>

1. *Nutriments → Étalonner*. Placer la sortie du tube dans une **éprouvette graduée vide**, jamais dans le réservoir.
2. **Amorcer** jusqu'à ce que le tube soit plein et sans bulles, puis vider l'éprouvette.
3. **Démarrer la mesure**. La pompe s'arrête seule après 10 secondes.
4. Lire le volume, l'inscrire, puis **Enregistrer**.
5. Refaire la mesure deux ou trois fois pour vérifier qu'elle donne à peu près le même résultat.

> **« Registre de doses plein » pendant cette étape ?** C'est attendu sur une machine neuve : tant que le débit d'une pompe est inconnu, chaque essai est gardé en note, et 8 essais remplissent le registre. Appuyer sur **Vérifier…**, puis **Tout valider**. **Enregistrer le débit de chaque pompe avant de passer à la suivante** limite le problème.

### Étape 6 : fixer les limites de chaque flacon

*Nutriments → Réglages → Dosage et limites*. Ces limites protègent les plantes si un réglage ou un capteur est mauvais.

| Réglage | Signification |
|---|---|
| **Minimum et maximum par dose** | La plus petite et la plus grande dose permises |
| **Durée d'impulsion** | Le plus court et le plus long temps de marche. **Proposer les impulsions depuis le débit** les calcule |
| **Par heure, par 24 h, par session** | Ce que ce flacon peut donner au total |

Toutes ces cases sont **obligatoires** : une case vide bloque le dosage automatique. Commencer avec des limites **basses**, puis augmenter au besoin.

### Étape 7 : régler la taille des doses

*Nutriments → ⚙ Boucle de contrôle*.

<p align="center"><img src="../05_logiciel/hydro-node/docs/screenshots/ui-rev2/02-1366-boucle-nutriments-ab.jpg" alt="Boucle de contrôle : dose de nutriments par litre" width="80%"></p>

- **Nutriments A+B** : la dose **totale** (A et B ensemble) pour un litre d'eau. La page montre le calcul pour votre réservoir.
- **Correction pH** : la dose de pH+ et celle de pH− pour un litre d'eau, et le nombre maximal de corrections par 24 heures.
- **Temps de mélange** : 5 minutes à l'origine.
- **Sécurité** : laisser *Exiger la circulation* activé.

> **Quelle dose choisir ?** Aucune valeur ne convient à tous les produits. Lire l'étiquette, puis faire un petit essai : ajouter une quantité connue dans un volume connu, mélanger, mesurer l'effet. Choisir une dose qui ne corrige **qu'une partie** de l'écart.

### Étape 8 : indiquer le volume d'eau

*Réservoir → Solution nutritive → Volume actuel (L) → Enregistrer*. Toutes les doses sont calculées à partir de ce nombre.

**Avec un capteur de niveau** (hydro-node2), la machine mesure elle-même le volume, une fois le capteur étalonné :

1. *Réservoir → Solution nutritive → Étalonner*.
2. Avec une quantité d'eau connue dans le réservoir, attendre que la lecture passe au vert, puis **Capturer** et inscrire les litres.
3. Ajouter ou retirer de l'eau, d'au moins 1 cm de hauteur, et refaire la même chose pour le second repère.
4. **Enregistrer**. La carte affiche alors le volume en litres.

Tant que le capteur n'est pas étalonné, la carte n'affiche que la distance, et le dosage automatique attend.

### Étape 9 : remplir et déclarer les flacons

Vider l'eau des essais, remplir avec les vrais produits, amorcer les tubes, puis *Nutriments → Remplir…* pour indiquer ce que contient chaque flacon. La capacité se règle dans *Réglages → Flacon*.

---

## 5. Démarrer une culture

### 1. Préparer l'eau à la main

La machine fait de **petites** corrections. Elle refuse de travailler si l'eau est trop loin de la cible :

| Mesure | Avant d'appuyer sur Départ |
|---|---|
| **pH** | Entre **4,8 et 6,8** (pour une plage de 5,6 à 6,0) |
| **Conductivité** | À moins de **1,00 mS/cm** de la cible |

Exemple : avec une cible de 1,5 mS/cm, de l'eau claire à 0,3 est trop loin. Ajouter d'abord des nutriments A et B, soit à la main, soit avec **Injecter** (voir [plus bas](#injecter-une-dose-soi-même)).

### 2. Choisir la recette et la plage de pH

Au **Tableau de bord** :

- **⚙ de la carte pH** : le pH minimum et maximum.
- **⚙ de la carte EC** : la recette. On peut en garder cinq. Chaque phase a une durée en jours, une cible en mS/cm et une proportion A:B.

Une recette modifiée ne s'applique qu'à la **prochaine** session.

### 3. Démarrer la circulation

*Réservoir → Circulation ON*. Elle reste en marche jusqu'à ce qu'on l'arrête.

### 4. Choisir ce que la machine corrige

Au Tableau de bord, **toucher la carte pH, la carte EC, ou les deux**. Ce choix se fait seulement à l'arrêt.

> **Pour une première fois**, choisir le **pH seul** et surveiller plusieurs corrections. Ajouter la conductivité ensuite.

### 5. Appuyer sur Départ

L'état passe à **En marche**, à la phase 1. Si la machine refuse, elle dit pourquoi.

Il est normal que **rien ne se passe pendant plusieurs minutes**. La machine attend que l'eau soit stable, et ne dose que si c'est nécessaire.

---

## 6. Au quotidien

**Chaque jour, en deux minutes :**
- [ ] Le pH et la conductivité sont dans les valeurs attendues.
- [ ] L'état affiche **En marche**, sans message sous le bandeau.
- [ ] La circulation tourne **vraiment** : regarder l'eau bouger. La machine sait qu'elle l'a commandée, pas que l'eau circule.
- [ ] Les flacons ne sont pas vides. Comparer avec la page, qui n'affiche qu'une **estimation**.
- [ ] Aucune fuite.

### Ajouter de l'eau

1. Ajouter l'eau dans le réservoir.
2. **Tout de suite après**, inscrire le nouveau volume dans *Réservoir → Volume actuel (L)*. Avec un capteur de niveau étalonné, il n'y a rien à inscrire : le volume suit le capteur.

Un volume faux donne des doses fausses.

### Remplir un flacon

1. Remplir le flacon.
2. *Nutriments → Remplir…*, puis choisir **Bouteille pleine**, **J'ai ajouté** ou **Elle contient maintenant**.

### Injecter une dose soi-même

Seulement quand le dosage automatique est à l'**arrêt**.

1. *Nutriments*, sur la carte du flacon : écrire le volume en mL dans **Dose manuelle**.
2. Vérifier la durée affichée, puis **Injecter**. Il n'y a **pas de confirmation** : la pompe part aussitôt.
3. La pompe s'arrête seule. On peut l'arrêter avant avec **Arrêter**.

Attendre ensuite la fin du temps de mélange avant une autre dose de la même boucle.

### Régler les lumières

<p align="center"><img src="images/eclairage.jpg" alt="Réglage des deux lumières" width="80%"></p>

| Bouton | Effet |
|---|---|
| **Schedule** | Enregistre les heures et suit l'horaire |
| **Forcer ON** | Allume, jusqu'à ce qu'on appuie sur **Schedule** |
| **Forcer OFF** | Éteint, jusqu'à ce qu'on appuie sur **Schedule** |

> Une lumière forcée **le reste**, même après un redémarrage. Penser à revenir à **Schedule**.

Sous chaque lumière, la case **Relais branché sur R2** (ou **R3**) dit si un relais est réellement branché sur cette sortie, dans **cette** machine. Si rien n'y est branché (c'est le cas sur hydro-node2), décocher la case : la lumière affiche *Non branchée* et reste éteinte. La recocher remet les heures enregistrées.

Une heure de fin plus petite que l'heure de début passe minuit : de 20:00 à 06:00, par exemple.

### Arrêter

**Arrêter** coupe les pompes et **termine la session**. Il n'y a pas de pause : le prochain **Départ** recommence à la **phase 1**. Les réglages, les flacons et les plafonds sont conservés.

### Changer toute la solution

1. **Arrêter**, puis *Circulation OFF*.
2. Vider, nettoyer, remplir.
3. Inscrire le nouveau volume, préparer l'eau, puis *Circulation ON*.
4. **Départ** repart à la phase 1. Pour continuer une culture déjà avancée, voir [Reprendre à la bonne phase](#reprendre-à-la-bonne-phase).

---

## 7. Après une coupure de courant

Au retour du courant, les pompes doseuses restent à l'arrêt. Aucune dose n'est refaite. La circulation et les lumières reprennent leur dernier réglage, si l'heure est connue pour les lumières à l'horaire.

**Si une culture était en cours, le dosage automatique ne reprend pas tout seul.** La page affiche « La machine a redémarré pendant une session » et un bouton **Décider…**

1. Vérifier l'heure dans *Connectivité*. Sans elle, la recette ne retrouve pas sa phase.
2. Appuyer sur **Décider…**. Si une dose a été coupée, choisir d'abord **Vérifier les doses…** ([voir plus bas](#doses-à-vérifier)), puis mesurer le contenu du flacon et le corriger avec *Remplir… → Elle contient maintenant*.
3. Choisir **Continuer la session** : la recette, sa phase et les plafonds sont conservés. Aucune pompe ne démarre encore.
4. Vérifier l'eau, puis appuyer sur **Départ**.

<p align="center"><img src="images/reprise_session.jpg" alt="Fenêtre de reprise après un redémarrage" width="80%"></p>

**Terminer la session** ferme la culture : le prochain **Départ** recommencera à la phase 1.

> **Version du programme.** Ces boutons existent à partir de la version `03e13018`. La version installée se lit dans *Connectivité → ⚙ Détails → Système*, à la ligne *Build*. Avec une version plus ancienne, il faut passer par **Arrêter**, puis [reprendre à la bonne phase](#reprendre-à-la-bonne-phase).

### Reprendre à la bonne phase

Utile après **Arrêter** ou après un défaut du capteur, qui terminent la session. Comme le prochain **Départ** recommence à la phase 1, préparer une recette qui commence là où la culture est rendue :

1. *Tableau de bord → ⚙ de la carte EC → Nouvelle…*
2. Y mettre seulement les phases **qui restent**. Raccourcir la première du nombre de jours déjà faits.
3. La sélectionner, puis **Départ**.

---

## 8. Entretien

| Quand | Quoi |
|---|---|
| **Chaque semaine, au début** | Vérifier le pH avec une solution connue. Étalonner si l'écart dépasse 0,1. Espacer ensuite si la mesure reste bonne |
| **Tous les 3 mois** | Étalonner la conductivité |
| **À chaque changement de solution** | Rincer les électrodes à l'eau, sans frotter la bulle de verre de l'électrode de pH |
| **Après avoir changé un tube ou un produit** | Mesurer à nouveau le débit de la pompe |
| **Régulièrement** | Chercher les fuites, les tubes usés ou écrasés |

**L'électrode de pH ne doit jamais sécher.** Si on la sort de l'eau, la ranger dans sa solution de conservation (KCl). Jamais dans l'eau distillée.

---

## 9. Messages et dépannage

### Messages de la machine

| Message | Signification | Quoi faire |
|---|---|---|
| **attente de stabilité** | Les mesures bougent encore | Attendre. C'est normal |
| **attente après dose**, **mélange en cours** | Le produit se mélange | Attendre. C'est normal |
| **dans la plage** | Tout va bien, rien à corriger | Rien |
| **au-dessus de la cible** | Trop de nutriments | Ajouter de l'eau, puis corriger le volume |
| **circulation arrêtée** | Le dosage l'exige | *Réservoir → Circulation ON* |
| **volume du réservoir inconnu** | Volume jamais inscrit, ou égal à 0 | Inscrire le volume |
| **bouteille vide** | L'estimation est trop basse pour la dose | Remplir, puis le déclarer |
| **limite de dose atteinte** | Un plafond est atteint | **Chercher pourquoi** avant de l'augmenter : mauvaise mesure, fuite, dose trop petite |
| **réglage incomplet** | Il manque un réglage | Suivre la ligne *Mise en service* |
| **Défaut capteur PHEC** | Le capteur ne répond plus ou donne une valeur impossible. La session est terminée | Vérifier ses fils et son alimentation. Quand il répond de nouveau : **Acquitter**, remettre la recette à la [bonne phase](#reprendre-à-la-bonne-phase), puis **Départ** |
| **pH haut** ou **pH bas (verrouillage)** | Le pH est trop loin pour de petites corrections | Voir [ci-dessous](#la-machine-sest-bloquée) |
| **EC haute** ou **EC basse (verrouillage)** | Idem pour la conductivité | Voir [ci-dessous](#la-machine-sest-bloquée) |
| **la condition persiste** | On a appuyé sur **Départ**, mais la mesure est encore trop loin | Continuer la correction à la main |
| **revue d'inversion** | La machine voulait corriger dans le sens contraire, moins d'une heure après une dose | La dose de pH est probablement **trop forte**. La réduire, puis **Départ** |
| **stabilisation trop longue** | L'eau n'est pas redevenue stable en 20 minutes | Vérifier la circulation et la position des électrodes |
| **La machine a redémarré pendant une session** | Coupure de courant pendant une culture | Voir la [section 7](#7-après-une-coupure-de-courant) |
| **doses à vérifier**, **registre de doses plein** | Des doses ont été interrompues | Voir [ci-dessous](#doses-à-vérifier) |

### La machine s'est bloquée

L'état affiche « arrêt sur défaut ». La culture n'est **pas** perdue. Ne pas appuyer sur **Arrêter** : cela terminerait la session et ramènerait la recette à la phase 1.

1. Vérifier la mesure avec un autre appareil. Une électrode sale ou sortie de l'eau donne de fausses valeurs.
2. Corriger le problème. Pour le pH, de petites **injections manuelles** sont permises pendant le blocage : attendre 5 minutes entre chacune. Si la conductivité est trop haute, ajouter de l'eau et corriger le volume.
3. Quand la mesure est revenue près de la cible, appuyer sur **Départ**. La même session reprend, à la même phase.

### Autres problèmes

| Problème | Solution |
|---|---|
| La page ne s'ouvre pas | Chercher le Wi-Fi de la machine et ouvrir `http://192.168.4.1/` |
| « Mot de passe refusé » | Le réseau précédent est conservé. Réessayer |
| Une lumière ne s'allume pas | Regarder si elle est forcée à OFF, ou affichée *Non branchée* (cocher **Relais branché**). Si la page affiche *Horloge indisponible*, régler l'heure |
| **Injecter** est grisé | La raison est écrite sur la carte : culture en marche, autre pompe active, débit inconnu… |
| La conductivité ne s'affiche pas | Confirmer la constante K (étape 2) |
| La conductivité reste à 2,000 | L'eau dépasse ce que l'électrode peut mesurer. Diluer |
| La pompe tourne, mais rien ne sort | Amorcer. Chercher une bulle, un tube plié ou un flacon vide |
| Les doses n'ont pas d'effet | Vérifier le volume inscrit, le débit de la pompe et la date du produit |
| La page semble figée | Regarder l'indicateur **En direct**, en haut à droite. Recharger la page |

### Doses à vérifier

Quand une dose est interrompue, la machine ne sait pas combien de liquide est vraiment sorti. Elle garde cette dose en note jusqu'à ce qu'on la vérifie. **À 8 doses à vérifier, elle refuse toute nouvelle dose.**

1. Appuyer sur **Vérifier…** dans le message, ou au bas de l'onglet *Nutriments*.
2. Pour chaque ligne, la page propose une quantité, calculée d'après le temps de marche. La corriger si on connaît la vraie valeur, puis **Valider**. **Tout valider** accepte toutes les valeurs affichées.

<p align="center"><img src="images/doses_a_verifier.jpg" alt="Liste des doses à vérifier" width="80%"></p>

Les amorçages et les mesures de débit faits **avant** de connaître le débit d'une pompe apparaissent aussi dans cette liste, même s'ils se sont bien terminés. Ils n'ont rien versé dans le réservoir : il suffit de les valider.

*(Version `03e13018` ou plus récente. Avec une version plus ancienne, la page n'offre pas ce moyen : demander à la personne qui s'occupe du programme.)*

### Raccourcis clavier

`1` à `6` : changer d'onglet · `Entrée` : valider · `Échap` : fermer sans enregistrer · `?` : aide.

### Demander de l'aide

*Connectivité → ⚙ Détails → Maintenance → Copier le diagnostic*. Ce texte décrit l'état de la machine. Y joindre une photo et quelques mots sur ce qui s'est passé.

> **L'envoyer en privé**, jamais dans un *Issue* GitHub public. Il ne contient aucun mot de passe, mais il contient l'adresse MAC de la machine, qui permet de calculer son mot de passe Wi-Fi d'origine.
