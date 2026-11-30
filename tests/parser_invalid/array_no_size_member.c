/* Flexible array members are not supported. */
struct Packet { int length; char payload[]; };
