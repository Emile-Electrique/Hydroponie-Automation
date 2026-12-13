# 02 · Architecture : comment la machine fonctionne

Cette note explique **ce qu'on a construit** et **ce que fait le programme**, sans supposer qu'on sait programmer. Elle a été écrite en lisant le [code](../05_logiciel/hydro-node/) installé dans la machine. Si les deux se contredisent, le code a raison.

Pour **se servir** de la machine, lire plutôt le **[Manuel d'utilisation](manuel_utilisation.md)**.

**Dans cette note**
1. [L'idée en une minute](#1-lidée-en-une-minute)
2. [Ce qu'on a construit](#2-ce-quon-a-construit)
3. [Le programme est une petite équipe](#3-le-programme-est-une-petite-équipe)
4. [Au démarrage](#4-au-démarrage)
5. [Mesurer](#5-mesurer)
6. [Décider](#6-décider)
7. [Doser](#7-doser)
8. [Attendre](#8-attendre)
9. [Quand quelque chose va mal](#9-quand-quelque-chose-va-mal)
10. [Ce que la machine retient](#10-ce-que-la-machine-retient)
11. [La page web et le réseau](#11-la-page-web-et-le-réseau)
12. [Où trouver quoi dans le code](#12-où-trouver-quoi-dans-le-code)
13. [Ce qui est prouvé, et ce qui ne l'est pas](#13-ce-qui-est-prouvé-et-ce-qui-ne-lest-pas)

---

## 1. L'idée en une minute

Les racines baignent dans de l'eau qui contient des nutriments. Deux choses doivent rester correctes :

- le **pH**, l'acidité de l'eau. Trop haut ou trop bas, la plante n'arrive plus à absorber ses nutriments ;
- la **conductivité** (notée **EC** dans la page web). Plus il y a de nutriments dissous, plus l'eau conduit l'électricité. C'est donc une façon de mesurer la « concentration du repas ».

Ces valeurs bougent sans arrêt, parce que les plantes boivent et mangent. La machine fait ce que ferait un jardinier prudent :

```mermaid
flowchart LR
    M["Mesurer"] --> C["Comparer<br/>à la cible"]
    C -->|"tout va bien"| M
    C -->|"hors cible<br/>depuis assez longtemps"| D["Ajouter<br/>une petite dose"]
    D --> A["Laisser<br/>mélanger"]
    A --> M
```

Tout l'art du programme est dans les mots « prudent », « petite » et « laisser mélanger ». On peut toujours ajouter un peu de produit plus tard. On ne peut pas en retirer.

---

## 2. Ce qu'on a construit

| Partie | Ce que c'est | Son rôle, comme dans un corps |
|---|---|---|
| **Capteur PHEC** | Un boîtier et deux électrodes plongées dans l'eau | Les **sens** : pH, conductivité, température |
| **ESP32** | Un petit ordinateur de la taille d'une boîte d'allumettes, avec le Wi-Fi | Le **cerveau** |
| **Carte de contrôle** | Le circuit qu'on a dessiné | Les **nerfs** : elle transforme un petit signal du cerveau en courant pour les moteurs |
| **4 pompes doseuses** | Nutriment A, nutriment B, pH+ et pH− | Les **mains** |
| **3 relais** | Des interrupteurs électriques : circulation, lumière 1, lumière 2 | Les **mains** aussi, pour le 120 V |
| **Page web** | Un site servi par la machine elle-même | Le **visage** : on y lit l'état, on y donne des ordres |

```mermaid
flowchart LR
    EAU[("Réservoir")] -->|"électrodes"| PHEC["Capteur PHEC"]
    PHEC -->|"mesures"| ESP["ESP32<br/>le programme"]
    ESP -->|"ordres"| CARTE["Carte de contrôle"]
    CARTE --> PD["4 pompes doseuses"]
    CARTE --> R["3 relais"]
    PD -->|"petites doses"| EAU
    R --> CIRC["Pompe de circulation"]
    R --> LUM["2 lumières"]
    CIRC -->|"brasse"| EAU
    ESP <-->|"Wi-Fi"| WEB["Page web"]
```

**Le choix le plus important : le cerveau est dans la machine.** Le téléphone et l'ordinateur ne sont que des télécommandes avec un écran. On peut fermer la page, perdre Internet ou éteindre l'ordinateur : la machine continue, et une pompe en marche s'arrête quand même au bon moment.

### Pourquoi un nouveau capteur ?

Le premier prototype mesurait le pH et la conductivité avec deux appareils séparés. Le pH devenait faux dès que l'autre sonde était dans l'eau. Un seul appareil fait maintenant les deux mesures. Il envoie des **nombres** au lieu d'une tension électrique, ce qui évite aussi les erreurs de conversion.

### Pourquoi deux nutriments, A et B ?

Concentrés et mélangés ensemble, certains ingrédients réagissent et forment un dépôt que la plante ne peut pas utiliser. On les garde donc dans deux flacons, et le programme ne les verse **jamais en même temps**.

---

## 3. Le programme est une petite équipe

L'ESP32 fait plusieurs choses à la fois. Le programme est donc organisé comme une équipe, où chacun a **un seul travail** et une **priorité**. Si deux membres veulent travailler en même temps, le plus important passe en premier.

| Membre de l'équipe | Son travail | Priorité |
|---|---|:-:|
| **Le minuteur** | Couper la pompe à la fin de la dose | À part, la plus haute |
| **Le lecteur** | Interroger le capteur chaque seconde | 5 |
| **Le décideur** | Vérifier la sécurité, décider des doses, tenir les comptes | 4 |
| **Le serveur web** | Envoyer la page, recevoir les clics | 3 |
| **L'assistant** | Lire l'horloge et les capteurs de niveau, s'il y en a | 2 |
| **Le messager** | Envoyer les mesures à un PC, si on l'active | 2 |
| **Le concierge** | Garder le Wi-Fi en vie, installer les mises à jour | 1 |

Deux règles tiennent l'équipe ensemble :

1. **Une seule personne a la clé des sorties.** Aucun membre n'allume une pompe directement. Il fait une demande à un « gardien » (`actuator_service`), qui vérifie qu'elle est permise. C'est ce qui garantit que deux pompes doseuses ne tournent jamais ensemble.
2. **Personne n'attend le réseau.** Le lecteur et le décideur passent avant le Wi-Fi. Un réseau lent ne retarde jamais l'arrêt d'une pompe.

---

## 4. Au démarrage

Dans l'ordre, dès que le courant arrive :

1. **Tout à l'arrêt.** Les 8 sorties sont coupées, avant même que le reste du programme commence.
2. **Relire sa mémoire** : réglages, étalonnages, contenu des flacons, registre des doses.
3. **Lire l'horloge**, si la machine en a une.
4. **Chercher une dose interrompue.** Si une pompe tournait pendant la coupure, la dose est notée « incertaine ». Elle n'est **jamais** refaite.
5. **Démarrer l'équipe** : le décideur, le lecteur, puis le Wi-Fi et la page web.

Le contrôle démarre donc avant le Wi-Fi, et ne l'attend pas.

---

## 5. Mesurer

Chaque seconde, l'ESP32 pose une question au capteur, et le capteur répond avec cinq nombres. Voici un vrai échange, enregistré le 2026-11-21 :

> **Question** : « Appareil 1, donne-moi tes 5 valeurs. »
> **Réponse** : `906, 294, 208, 147, 191`

Le programme traduit :

| Nombre reçu | Calcul | Résultat |
|:-:|---|---|
| 906 | ÷ 100 | **pH 9,06** |
| 294 | en µS/cm | **conductivité 0,294 mS/cm** |
| 208 | ÷ 10 | **20,8 °C** |
| 147 et 191 | | TDS et salinité, affichés pour information |

(Le capteur n'était pas encore étalonné ce jour-là : ces nombres montrent le calcul, pas une vraie valeur de pH.)

### Peut-on croire cette mesure ?

Une mauvaise mesure pourrait mener à une mauvaise dose. Chaque réponse passe donc quatre contrôles :

1. **Est-elle intacte ?** Le capteur ajoute un code de vérification (CRC) à chaque réponse. S'il ne correspond pas, la réponse est jetée.
2. **Est-elle possible ?** Une température hors de 0 à 60 °C, par exemple, est refusée.
3. **Est-elle récente ?** Après 3 secondes, une mesure est considérée comme périmée.
4. **Le capteur est-il installé dans ses habitudes ?** Après une connexion, le programme attend 10 secondes, puis 3 bonnes réponses de suite, avant de s'y fier.

Enfin, le décideur n'utilise pas la dernière valeur seule, mais **celle du milieu parmi les trois dernières** (la médiane). Si on reçoit 5,9 · 9,4 · 5,9, il retient 5,9 : une valeur folle isolée ne compte pas.

---

## 6. Décider

Le programme surveille deux choses **indépendantes**, appelées **boucles** : une pour le pH, une pour la conductivité. On peut activer l'une, l'autre ou les deux.

### La boucle de pH

On donne un **minimum** et un **maximum** (5,6 et 6,0 à l'origine). Entre les deux, le programme ne fait **rien**. Il ne cherche pas à atteindre le milieu : ce serait doser sans raison.

Toutes les 30 secondes, il se pose ces questions dans l'ordre. Un seul « non » suffit pour ne rien faire :

```mermaid
flowchart TB
    Q1{"La circulation<br/>est en marche ?"} -->|oui| Q2{"La mesure est<br/>fiable et récente ?"}
    Q2 -->|oui| Q3{"Le pH est stable<br/>depuis 2 minutes ?"}
    Q3 -->|oui| Q4{"L'attente après la dose<br/>précédente est finie ?"}
    Q4 -->|oui| Q5{"Hors de la plage<br/>depuis 30 secondes ?"}
    Q5 -->|oui| Q6{"Les limites de dose<br/>sont respectées ?"}
    Q6 -->|oui| DOSE["Une dose de pH+<br/>ou de pH−"]
    Q1 -->|non| RIEN["Ne rien faire,<br/>et dire pourquoi"]
    Q2 -->|non| RIEN
    Q3 -->|non| RIEN
    Q4 -->|non| RIEN
    Q5 -->|non| RIEN
    Q6 -->|non| RIEN
```

La raison du refus s'affiche dans la page : « attente de stabilité », « circulation arrêtée », « limite de dose atteinte »…

**Le piège du yoyo.** Trop d'acide, puis trop de base, puis trop d'acide… Pour l'éviter, si le programme veut corriger dans le sens contraire moins d'une heure après la dernière dose de pH, il s'arrête et demande à un humain de regarder.

### La boucle de conductivité

Les besoins changent quand la plante grandit. On donne donc une **recette** : une liste de phases.

| Phase | Durée | Cible | Proportion A:B |
|:-:|---|---|---|
| 1 | 7 jours | 0,6 mS/cm | 1:1 |
| 2 | 7 jours | 1,4 mS/cm | 150:100 |
| 3 | 7 jours | 1,5 mS/cm | 1:1 |

*(Exemple pour comprendre, pas un conseil de culture.)*

Le programme compte les jours depuis le départ et change de phase tout seul. Après la dernière, il garde la dernière cible.

Il ajoute des nutriments seulement si la conductivité reste **plus de 0,10 sous la cible pendant 2 minutes**. Si elle est trop **haute**, il ne peut rien faire : les nutriments ne se retirent pas. Il faut ajouter de l'eau à la main.

### Combien ajouter ?

On règle une dose **par litre d'eau**, et le programme multiplie par le volume du réservoir. Exemple avec 60 L, 0,5 mL/L et une proportion 150:100 :

> 60 L × 0,5 mL/L = **30 mL** au total → **18 mL de A**, puis **12 mL de B**

C'est pourquoi le volume du réservoir doit toujours être à jour. S'il est faux, toutes les doses le sont aussi.

---

## 7. Doser

Une pompe ne sait pas compter les millilitres. Elle tourne, ou elle ne tourne pas. Le programme transforme donc un volume en **durée** :

> **durée = volume ÷ débit de la pompe**
> Si une pompe débite 2 mL par seconde, 18 mL demandent 9 secondes.

Le débit de chaque pompe se mesure une fois, avec une éprouvette. **Sans cette mesure, le programme refuse de doser** : il n'invente jamais un chiffre.

Voici ce qui se passe pendant une dose :

```mermaid
sequenceDiagram
    participant D as Décideur
    participant R as Registre (mémoire)
    participant G as Gardien des sorties
    participant P as Pompe
    D->>D: Vérifie toutes les limites
    D->>R: « Je vais verser 18 mL de A »
    Note over R: Écrit AVANT de démarrer
    D->>G: Demande 9 secondes de pompe A
    G->>P: Marche
    Note over G,P: Le minuteur tourne dans l'ESP32
    G->>P: Arrêt après 9 secondes
    D->>R: « Versé 18 mL », flacon A mis à jour
```

### Pourquoi écrire avant d'agir ?

Imaginez une panne de courant au milieu d'une dose. Si la machine n'avait rien écrit, elle redémarrerait en pensant que rien n'a été versé, et doserait **une deuxième fois**. Comme l'intention est écrite d'abord, elle sait qu'une dose a peut-être eu lieu. Dans le doute, elle compte la dose entière et ne la refait pas.

### Les limites, l'une dans l'autre

| Limite | Qui la fixe |
|---|---|
| 300 secondes par dose | Le programme. Impossible à dépasser |
| Minimum et maximum par dose | Vous, pour chaque flacon |
| Maximum par heure, par 24 h et par session | Vous, pour chaque flacon |
| Nombre de corrections de pH par 24 h | Vous |

Une limite vide ne veut **pas** dire « illimité » : elle bloque le dosage automatique. Une dose trop petite pour être fiable est **refusée**, jamais arrondie vers le haut.

---

## 8. Attendre

Juste après une dose, le produit est encore concentré à un endroit. Mesurer trop tôt donnerait une fausse valeur, et une deuxième dose inutile. Après chaque dose, le programme impose donc :

1. **5 minutes de mélange** (réglable) ;
2. puis **2 minutes de mesures stables** : le pH ne doit pas varier de plus de 0,05, ni la conductivité de plus de 0,03 mS/cm ;
3. puis la mesure doit **rester** hors cible assez longtemps pour justifier une nouvelle dose.

Avec les réglages d'origine, cela donne au plus :

| Correction | Déroulement | Temps minimum avant la suivante |
|---|---|---|
| pH | dose → 5 min → 2 min de stabilité | environ 7 à 8 minutes |
| Nutriments | A → 5 min → B → 5 min → 2 min de stabilité | environ 12 minutes |

La machine est lente **exprès**. Elle corrige en plusieurs petites étapes, en vérifiant l'effet entre chacune. Si l'eau n'est toujours pas stable 20 minutes après une dose, elle s'arrête et le signale.

---

## 9. Quand quelque chose va mal

Le principe est toujours le même : **dans le doute, arrêter les pompes et le dire**.

| Situation | Ce que fait le programme |
|---|---|
| Le capteur ne répond plus | Toutes les pompes doseuses s'arrêtent, la session se termine et tout reste bloqué jusqu'à ce qu'on appuie sur **Acquitter**. Une seule réponse manquée ne suffit pas |
| Le pH sort de 4,8 à 6,8 | Il arrête de doser : l'écart est trop grand pour de petites corrections |
| La conductivité est à plus de 1,00 mS/cm de la cible | Idem |
| La circulation s'arrête pendant une dose | La pompe doseuse s'arrête |
| Un flacon est estimé vide | Il refuse la dose |
| Deux clics sur le même bouton | Une seule dose : chaque demande a un numéro unique |
| La page se ferme ou le Wi-Fi tombe | Rien ne change, la machine continue |
| Panne de courant | Tout à l'arrêt au retour. Aucune dose n'est refaite, et le dosage automatique attend une décision humaine |
| La mémoire ne peut plus être lue | Il mesure, mais ne dose plus |

Les seuils de pH de ce tableau s'adaptent si on élargit la plage permise.

> **Protection présente mais inactive.** Le programme sait détecter une correction qui n'a aucun effet, ou l'effet contraire. Mais il faut d'abord lui dire quel effet attendre, et cette valeur n'est pas réglée. Aujourd'hui, ce contrôle ne fait donc rien ([PO-33](../00_gestion_projet/points_ouverts.md)).

---

## 10. Ce que la machine retient

| Survit à une panne de courant | Est perdu |
|---|---|
| Réglages, recettes, étalonnages | Le graphique de la page web |
| Contenu estimé des flacons | Les anciennes mesures : la machine ne les enregistre pas |
| Registre des doses et plafonds | L'heure, sans horloge ni serveur de temps |
| Date de début de la session | |
| Choix des lumières et de la circulation | |

Les plafonds par heure et par jour survivent aussi. Redémarrer la machine ne donne donc pas le droit de doser davantage.

### Deux horloges

La machine utilise deux notions du temps, exprès :

- un **chronomètre**, qui part de zéro à chaque démarrage et ne s'arrête jamais. Il sert à tout ce qui touche à la sécurité : durée d'une dose, attentes, plafonds ;
- un **calendrier**, qui donne la date et l'heure. Il sert seulement aux lumières, aux phases de la recette et aux dates envoyées au PC.

Si quelqu'un change l'heure, ou si elle est fausse, les doses ne sont pas touchées.

---

## 11. La page web et le réseau

La page est rangée **dans** l'ESP32. Quand on l'ouvre, c'est la machine qui l'envoie. Rien ne vient d'Internet.

- La machine envoie les nouvelles valeurs à la page toutes les **2 secondes**.
- Quand on clique, la page envoie une **demande**. C'est le décideur qui accepte ou refuse. La page ne commande jamais une pompe elle-même.
- Si deux personnes ont la page ouverte, une demande basée sur un état dépassé est refusée, sauf **Arrêter**, qui est toujours accepté.

**Wi-Fi.** Sans réseau connu, la machine crée le sien. Si le réseau du local tombe, elle recrée le sien après 10 secondes. On peut donc toujours la joindre.

**Envoi à un PC.** La machine peut publier ses mesures pour qu'un ordinateur les conserve. Cette partie est prête du côté de la machine, mais le programme du PC qui les recevrait n'existe pas encore.

---

## 12. Où trouver quoi dans le code

Le code est séparé en deux. C'est ce qui permet de le tester sans machine :

- **la réflexion** ([`lib/hydro_core`](../05_logiciel/hydro-node/lib/hydro_core/src/)) : décisions et calculs. Aucun contact avec le matériel ;
- **les muscles** ([`src`](../05_logiciel/hydro-node/src/)) : lire le capteur, allumer une sortie, gérer le Wi-Fi.

| Je cherche… | Fichier |
|---|---|
| Les décisions de dosage | [`hc_engine.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_engine.cpp), fonction `decide` |
| Le calcul des doses et de la proportion A:B | [`hc_dose.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_dose.cpp) |
| Le registre des doses et les plafonds | [`hc_ledger.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_ledger.cpp) |
| Le contenu des flacons | [`hc_inventory.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_inventory.cpp) |
| La traduction des réponses du capteur | [`hc_phec.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_phec.cpp) |
| Les valeurs d'origine de tous les réglages | [`hc_config.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_config.cpp), fonction `configDefaults` |
| Le gardien des sorties | [`actuator_service.cpp`](../05_logiciel/hydro-node/src/actuator_service.cpp) et [`hc_outputs.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_outputs.cpp) |
| Les numéros de broches | [`hardware_profile.h`](../05_logiciel/hydro-node/src/hardware_profile.h) |
| L'ordre de démarrage | [`main.cpp`](../05_logiciel/hydro-node/src/main.cpp) |
| La page web | [`web/app.js`](../05_logiciel/hydro-node/web/app.js) |

En tout : environ 29 000 lignes pour le programme, 8 000 pour la page web et 7 500 de tests.

Les broches, la compilation et l'installation sont décrites dans la [section logicielle](../05_logiciel/README.md).

---

## 13. Ce qui est prouvé, et ce qui ne l'est pas

| | |
|---|---|
| ✅ **Vérifié sur ordinateur** | 205 tests automatiques : décisions, calculs, pannes, coupures de courant simulées |
| ✅ **Vérifié sur la machine** | Lecture du capteur, Wi-Fi, page web |
| ⚪ **Pas encore vérifié** | Les pompes et les relais avec ce programme, l'étalonnage du capteur, et surtout l'effet réel des doses sur l'eau |

Des tests réussis prouvent que le programme suit ses règles. Ils ne prouvent pas que les règles sont bonnes pour les plantes. C'est le but des [tests sur la machine](../07_tests/README.md).
