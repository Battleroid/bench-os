# Sim versions of the README previews (build with -DT5_OPEN_FONTS=ON). The README itself uses shots from the device.
wait 2200
shot readme-1-desktop
open thermal
wait 900
shot readme-2-thermal
key w ctrl
wait 200
dtap 1200 300
wait 600
tap 368 230
wait 300
shot readme-3-applications
key w ctrl
wait 200
open mesh
wait 600
tap 453 234
wait 900
shot readme-4-mesh
key w ctrl
wait 200
open about
wait 1500
shot readme-5-about
key w ctrl
wait 200
open picture
wait 800
shot readme-6-open
