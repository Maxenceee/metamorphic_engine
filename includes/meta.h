#ifndef META_H
#define META_H

#define RESET   "\033[0m"

#define C1 "\033[38;2;255;165;0m"
#define C2 "\033[38;2;255;120;0m"
#define C3 "\033[38;2;255;60;0m"
#define C4 "\033[38;2;255;0;0m"
#define C5 "\033[38;2;255;80;0m"
#define C6 "\033[38;2;255;160;0m"
#define C7 "\033[38;2;255;220;0m"
#define C8 "\033[38;2;255;255;0m"

#define PADDING "               "

#define MT_PHOENIX  \
	PADDING C1 " .\\\\            //." RESET "\n" \
	PADDING C1 ". \\ \\          / /." RESET "\n" \
	PADDING C2 ".\\  ,\\     /` /,.-" RESET "\n" \
	PADDING C3 " -.   \\  /'/ /  ." RESET "\n" \
	PADDING C4 " ` -   `-'  \\  -" RESET "\n" \
	PADDING C5 "   '.       /.\\`" RESET "\n" \
	PADDING C6 "      -    .-" RESET "\n" \
	PADDING C7 "      :`//.'" RESET "\n" \
	PADDING C8 "      .`.'" RESET "\n" \
	PADDING C8 "      .'" RESET "\n"

#define MT_HEADING \
    C1 "Meta" RESET \
    C2 "morp" RESET \
    C3 "hic " RESET \
    C4 "Engi" RESET \
    C5 "ne - " RESET \
    C6 "Payl" RESET \
    C7 "oad " RESET \
    C8 "Anal" RESET \
    C8 "ysis" RESET

#endif /* META_H */