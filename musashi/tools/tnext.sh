#!/bin/bash
# next N places of ~/tl/places
end=$((SECONDS+${T:-160})); while [ $SECONDS -lt $end ] && [ -s $HOME/tl/places ] && [ ! -s $HOME/tl/crashed ]; do p=$(head -1 $HOME/tl/places); sed -i 1d $HOME/tl/places; $HOME/tl/tour.sh "$p" >> $HOME/tl/tour.txt; done
n=$(wc -l < $HOME/tl/tour.txt); echo "done $n, left $(wc -l < $HOME/tl/places)"; tail -22 $HOME/tl/tour.txt | awk -F'|' '{split($3,a," "); if(a[4]>17.2||$2!~/=1/||length($6)>3||$4!~/65/) print}'
