#ifndef __ENCODERS_H__
#define __ENCODERS_H__

void start_encoder_inc_task(int slot_num);
void start_encoderAS5600_task(int slot_num);
void start_briterEncoderCANopen_task(int slot_num);

#endif // __ENCODERS_H__
