# Points ouverts

Questions à trancher et tâches en suspens. Quand un point est réglé, le déplacer dans **Réglés**, avec la date et la preuve.

Priorité : 🔴 bloquant pour la phase en cours · 🟠 important · 🟢 amélioration.

## Programme et électronique

| ID | Prio. | Sujet | Constat | À faire |
|---|:-:|---|---|---|
| PO-01 | 🟠 | Sources KiCad absentes | Le [code](../05_logiciel/README.md) est maintenant dans le dépôt, mais pas les fichiers sources de la carte. | Ajouter le projet KiCad dans [`kicad/`](../03_electrique/carte_de_controle/kicad/README.md). |
| PO-30 | 🟠 | Accès à la machine | La page web n'a pas de mot de passe (`HYDRO_WEB_AUTH = 0`), et le mot de passe Wi-Fi d'origine se calcule à partir de l'adresse MAC. | Changer le mot de passe Wi-Fi de chaque machine. Remettre celui de la page web avant de confier une machine à quelqu'un, et tirer le mot de passe Wi-Fi au hasard. |
| PO-02 | 🔴 | Numéros des pompes | Dans le programme, P1 à P4 = GPIO 4, 2, 15, 16. D'après le schéma, ces broches sortent sur les bornes F1, P4, P3 et P2. La borne P1 (GPIO 17) est libre. | Activer chaque pompe avec de l'eau et noter la borne qui réagit. Corriger ensuite le programme ou l'étiquetage de la carte. |
| PO-31 | 🟠 | Reprise après une coupure de courant | **Corrigé dans le code** (version `03e13018`), installé sur hydro-node2 le 2026-12-16 (`044fbffc`), pas encore vérifié. Avant, **Départ** était refusé et la page n'offrait aucun choix. | Installer, puis couper le courant pendant une session d'essai, pompes hors tension, et vérifier que **Continuer** puis **Départ** reprennent à la même phase. |
| PO-32 | 🟠 | Registre de doses plein | **Corrigé dans le code** (version `03e13018`), installé sur hydro-node2 le 2026-12-16 (`044fbffc`), pas encore vérifié. Après 8 doses interrompues, toute dose était refusée sans recours. La page permet maintenant de les vérifier. | Installer, interrompre une injection d'eau, puis la valider dans la page. |
| PO-34 | 🔴 | Étalonnages comptés comme incertains | Un amorçage ou une mesure de débit **terminé normalement** est noté incertain si le débit de la pompe est encore inconnu. Sur une machine neuve, amorcer et mesurer les 4 pompes une fois suffit à remplir le registre. Reproduit sur le moteur de contrôle. | Contournement : **Tout valider** (PO-32). Correction : dans `ledgerRecordOutcome` (`hc_ledger.cpp`), classer comme terminée une action achevée qui n'a rien versé dans le réservoir. |
| PO-36 | 🟠 | Étalonnage du niveau (hydro-node2) | Le VL53L0X est lu (environ 303 mm, écart-type 0,9 mm le 2026-12-16), mais aucun étalonnage n'est enregistré : la carte n'affiche que la distance et le dosage automatique attend un volume. La capacité de la cuve est notée 50 L. | Faire l'étalonnage à deux repères sur la cuve réelle (*Réservoir → Étalonner*). Pour un étalonnage par défaut dans le code : relever la distance du capteur au fond et au niveau plein. |
| PO-37 | 🟢 | Place libre dans la mémoire du programme | Depuis `044fbffc`, l'image occupe 90,04 % de la partition de mise à jour (153 Kio libres) : `check_app_size.py` avertit sous 10 %. | Surveiller à chaque ajout ; alléger la page ou agrandir les partitions avant d'ajouter une fonction importante. |
| PO-35 | 🟢 | Portée d'un verrouillage | Les notes du programme disent qu'un pH hors limites n'arrête pas la boucle de conductivité. En réalité, il suspend toute la session. Vérifié sur le moteur de contrôle. | Décider du comportement voulu, puis corriger les notes ou le code. |
| PO-33 | 🟠 | Détection des corrections sans effet | Le programme sait s'arrêter après 3 corrections inefficaces, ou au premier effet contraire. Mais les seuils `ph_min_response` et `ec_min_response_ms_cm` ne sont pas réglés et n'apparaissent pas dans la page : la protection est **inactive**. | Mesurer l'effet réel d'une dose, puis régler ces seuils. Les ajouter à la page. |
| PO-27 | 🟠 | Alimentation 3,3 V | À pleine puissance Wi-Fi, la liaison tombait après 12 à 118 s. Le programme limite donc l'émission à 9,5 dBm, ce qui réduit la portée. Cause probable : le 3,3 V faiblit. | Tester avec l'alimentation 12 V de la machine plutôt que l'USB ; ajouter un condensateur de 470 à 1000 µF entre 3V3 et GND. |
| PO-28 | 🟠 | Horloge DS3231 | Aucun appareil détecté sur le bus I²C le 2026-11-20. Toujours absente de hydro-node2 le 2026-12-16 : seul le capteur de niveau VL53L0X répond. | Vérifier l'alimentation 3,3 V, la masse, SDA sur GPIO 21 et SCL sur GPIO 22. Relancer `i2c-scan` dans la console. |
| PO-29 | 🟠 | Pompe P3 au démarrage | GPIO 15 est tirée vers le haut par l'ESP32 au démarrage. Le rappel de 10 kΩ de la carte devrait suffire, mais ce n'est pas mesuré. | Observer P3 pendant plusieurs démarrages avec une charge témoin (TEST-02). |
| PO-04 | 🟠 | Schéma de branchement | Les anciens diagrammes sont archivés et se contredisent sur les relais. Les deux machines diffèrent : lumières sur R2 et R3 (GPIO 26 et 27) sur hydro-node seulement ; hydro-node2 n'a rien sur R2 et R3 et porte le [VL53L0X](../03_electrique/schemas_de_branchement/capteur_vl53l0x.md) sur R4, DC et RST. | Produire un schéma à jour par machine, vérifié sur la machine : circulation = GPIO 25 sur les deux. |
| PO-12 | 🟠 | Protection du secteur | Aucun fusible ni interrupteur entre l'embase C14 et le reste. | Embase C14 avec porte-fusible et interrupteur ; dimensionner le fusible. |
| PO-07 | 🟠 | BOM de fabrication | `bom.csv` ne contient ni R14 ni C2, présents au schéma. C4 et C5 sont notés 16 V au schéma et 25 V dans la BOM. | Régénérer la BOM depuis KiCad et vérifier la carte assemblée. |
| PO-08 | 🟠 | Pièces sans référence d'achat | J1, J2, J3, J8, J9 et U1, ainsi que les fiches mâles des borniers Phoenix. | Compléter la [BOM de la carte](../06_BOM/bom_carte_de_controle.csv). |
| PO-13 | 🟢 | Sorties C7 | Prévues pour 2,5 A (CEI 60320). | Indiquer la puissance maximale par lumière, ou passer à des prises NEMA 5-15. |
| PO-14 | 🟢 | Connecteur J3 | V+ et V− sans fonction documentée. | Documenter l'usage prévu. |

## Machine et pièces

| ID | Prio. | Sujet | Constat | À faire |
|---|:-:|---|---|---|
| PO-24 | 🟠 | Oxygène dissous | Ni le capteur PHEC ni le programme ne le mesurent. | Décider : ajouter un capteur ou abandonner EF-03. |
| PO-26 | 🟠 | Pompes et tubes | Débit, courant, diamètres et matériau non notés. | Compléter la [BOM](../06_BOM/README.md) ; vérifier que les tubes résistent aux correcteurs de pH. |
| PO-18 | 🟠 | Achat du capteur PHEC | Fournisseur et prix non notés. | Compléter la BOM et le [registre des dépenses](../09_finances/registre_depenses.csv). |
| PO-21 | 🟠 | Structure | Les modèles 3D n'ont ni cotes ni matériaux. Le support de culture fait-il partie de la machine vendue ? | Compléter la [section mécanique](../04_mecanique/README.md). |

## Réglés

| ID | Date | Résolution |
|---|---|---|
| PO-23 | 2026-11-17 | Constante K de l'électrode : **1,0**, lue sur l'étiquette. Plage de 0 à 2 mS/cm. |
| PO-25 | 2026-11-17 | Le module RS485 fonctionne en 3,3 V, vérifié par les réponses du capteur. |
| PO-20 | 2026-12-13 | Le programme actuel utilise la carte de contrôle et les relais du premier prototype. |
| PO-15 | 2026-12-13 | GPIO 21 sert au bus I²C (SDA). |
| PO-03, 05, 06, 09, 10, 11, 16 | 2026-12-13 | Sans objet : ils concernaient les capteurs analogiques et l'écran du premier prototype, retirés. |
| PO-17 | 2026-12-13 | Licence MIT ajoutée (DEC-012). |
| PO-19 | 2026-12-13 | Cause des mauvaises mesures documentée ([log](../10_log/2026-12-13_nouveau-capteur.md)). |
| PO-22 | 2026-12-13 | [Entente](equipe_et_roles.md#entente-entre-collaborateurs) précisée. |
