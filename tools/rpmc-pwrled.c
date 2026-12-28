#include <stdio.h>
#include <string.h>
#include <bcm2835.h>

#define SRCLK 22
#define RCLK  23
#define SER   26

int main(int argc, char **argv)
{
    unsigned char data;

    if (argc != 2) {
        printf("Usage: %s on|off\n", argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "on") == 0)
        data = 0x80;
    else if (strcmp(argv[1], "off") == 0)
        data = 0x00;
    else {
        printf("Specify on or off\n");
        return 1;
    }

    if (!bcm2835_init()) {
        printf("GPIO init error\n");
        return 1;
    }

    bcm2835_gpio_write(SRCLK, LOW);
    bcm2835_gpio_write(RCLK, LOW);
    bcm2835_gpio_write(SER, LOW);

    bcm2835_gpio_fsel(SRCLK, BCM2835_GPIO_FSEL_OUTP);
    bcm2835_gpio_fsel(RCLK, BCM2835_GPIO_FSEL_OUTP);
    bcm2835_gpio_fsel(SER, BCM2835_GPIO_FSEL_OUTP);

    for (int i = 0; i < 8; i++) {
        bcm2835_gpio_write(SER, (data >> i) & 1);
        bcm2835_delayMicroseconds(10);

        bcm2835_gpio_write(SRCLK, HIGH);
        bcm2835_delayMicroseconds(10);

        bcm2835_gpio_write(SRCLK, LOW);
        bcm2835_delayMicroseconds(10);
    }

    bcm2835_gpio_write(RCLK, HIGH);
    bcm2835_delayMicroseconds(10);
    bcm2835_gpio_write(RCLK, LOW);

    bcm2835_close();

    printf("LED data = 0x%02X\n", data);

    return 0;
}
