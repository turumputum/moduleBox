

#gcc -g stdcommands_unit.c -o .build/stdcommands_unit

all: mblog crosslink_expr_test retractor_motion_test briter_canopen_test tachometer_meter_test

mblog:
	gcc -g mblog.c -o .build/mblog

crosslink_expr_test:
	gcc -g -Wall -I../components/reporter/include crosslink_expr_test.c -lm -o .build/crosslink_expr_test
	./.build/crosslink_expr_test

retractor_motion_test:
	gcc -std=c11 -Wall -Wextra -Werror -I../components/retractor/include retractor_motion_test.c ../components/retractor/retractor_motion.c -o .build/retractor_motion_test
	./.build/retractor_motion_test

briter_canopen_test:
	gcc -std=c11 -Wall -Wextra -Werror -I../components/encoders/include briter_canopen_test.c -o .build/briter_canopen_test
	./.build/briter_canopen_test

tachometer_meter_test: | .build
	gcc -std=c11 -Wall -Wextra -Werror -I../components/in_out tachometer_meter_test.c -o .build/tachometer_meter_test
	./.build/tachometer_meter_test

.build:
	mkdir -p $@

