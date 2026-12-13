# Glossaire

| Terme | Définition |
|---|---|
| **4–20 mA (boucle de courant)** | Signal industriel où la grandeur mesurée est représentée par un courant entre 4 et 20 mA. Il résiste au bruit et à la longueur des câbles, et un courant nul signale une coupure. |
| **ADC** | Convertisseur analogique-numérique : transforme une tension en nombre. Celui de l'ESP32 a une résolution de 12 bits (0 à 4095). |
| **BOM** | *Bill of Materials* : liste de toutes les pièces nécessaires pour fabriquer un produit. |
| **Boucle fermée** | Régulation dans laquelle la mesure est comparée en continu à une consigne pour corriger automatiquement l'écart. |
| **CE (conductivité électrique)** | Capacité de la solution à conduire le courant, proportionnelle à sa concentration en sels dissous. Unités : mS/cm ou µS/cm. |
| **Côté bas (commutation)** | Montage où l'interrupteur (ici un MOSFET) est placé entre la charge et la masse ; la charge reste reliée en permanence au + de l'alimentation. |
| **DDFT** | Disjoncteur différentiel de fuite à la terre (*GFCI* en anglais) : coupe le courant en cas de fuite vers la terre. Indispensable près de l'eau. |
| **Diode de roue libre** | Diode placée en parallèle d'une charge inductive (moteur) pour absorber la surtension produite à la coupure. |
| **DWC / NFT** | Techniques hydroponiques : culture en eau profonde (*Deep Water Culture*) et film nutritif (*Nutrient Film Technique*). |
| **ESP32** | Microcontrôleur d'Espressif avec Wi-Fi et Bluetooth intégrés. |
| **Étalonnage** | Comparaison d'un instrument avec une référence connue, pour en corriger les mesures. |
| **Gerber** | Format de fichiers standard utilisé pour fabriquer un circuit imprimé. |
| **Constante K** | Caractéristique d'une électrode de conductivité. Elle fixe sa plage de mesure : K = 1 va jusqu'à 2 mS/cm. |
| **GPIO** | Broche d'entrée/sortie à usage général d'un microcontrôleur. |
| **MQTT** | Protocole léger pour publier des mesures sur un réseau local. |
| **Modbus RTU** | Protocole industriel : l'ESP32 pose une question, le capteur répond avec ses registres et une somme de contrôle (CRC). |
| **Micrologiciel** | Logiciel embarqué qui tourne sur le microcontrôleur (*firmware*). |
| **I²C** | Bus à deux fils (SDA et SCL) pour relier des modules proches, comme une horloge. |
| **MOSFET** | Transistor à effet de champ utilisé ici comme interrupteur électronique. |
| **OD (oxygène dissous)** | Quantité d'oxygène dissous dans l'eau, en mg/L ou en % de saturation. |
| **PCB / PCBA** | Circuit imprimé (*Printed Circuit Board*) ; *PCBA* : circuit imprimé assemblé avec ses composants. |
| **Pompe péristaltique** | Pompe qui écrase un tube souple avec des galets : le liquide ne touche que le tube, et le volume par tour est régulier. |
| **pH** | Mesure de l'acidité d'une solution, de 0 (très acide) à 14 (très basique) ; 7 est neutre. En hydroponie, on vise généralement 5,5 à 6,5. |
| **Relais statique (SSR)** | Relais électronique sans pièce mobile (*Solid State Relay*), commandé par une faible tension continue. |
| **RS485** | Liaison série sur deux fils (A et B), qui résiste au bruit et aux longs câbles. |
| **Shunt** | Résistance de valeur connue qui convertit un courant en tension (loi d'Ohm : V = R × I). |
| **Solution tampon** | Solution de pH connu et stable, utilisée pour étalonner une électrode de pH. |
| **TDS** | Matières dissoutes totales (*Total Dissolved Solids*), estimées à partir de la conductivité. |
| **UART** | Liaison série simple entre deux appareils : un fil pour émettre (TX), un pour recevoir (RX). |
