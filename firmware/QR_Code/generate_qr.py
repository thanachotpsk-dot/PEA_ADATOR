import os
import sys
import subprocess

# 1. Ensure dependencies are present
try:
    import qrcode
    from PIL import Image, ImageDraw
except ImportError:
    print("Installing missing dependencies...")
    subprocess.check_call([sys.executable, "-m", "pip", "install", "qrcode[pil]", "pillow"])
    import qrcode
    from PIL import Image, ImageDraw

def generate_pea_qr(device_id, output_path, logo_path):
    url = f"http://pea-evadaptor.devonix.dev/?device_id={device_id}"
    print(f"Generating scannable QR Code for {device_id} pointing to: {url}")

    # Use High error correction (H) so we can place a logo in the center safely
    qr = qrcode.QRCode(
        version=5,
        error_correction=qrcode.constants.ERROR_CORRECT_H,
        box_size=12,
        border=4
    )
    qr.add_data(url)
    qr.make(fit=True)

    # Generate QR Image (PEA Purple color #70065C / RGB: 112, 6, 92)
    qr_img = qr.make_image(fill_color="#70065c", back_color="white").convert('RGB')
    width, height = qr_img.size

    # Size of the logo in the center (about 26% of the QR code width)
    logo_size = int(width * 0.26)
    logo_margin = (width - logo_size) // 2

    # Create transparent layer for emblem overlay
    logo_layer = Image.new("RGBA", qr_img.size, (0, 0, 0, 0))
    draw = ImageDraw.Draw(logo_layer)

    # Draw solid white rounded rectangle behind logo to clear the QR code patterns (tight margin of 2px)
    try:
        draw.rounded_rectangle(
            [logo_margin - 2, logo_margin - 2, logo_margin + logo_size + 2, logo_margin + logo_size + 2],
            radius=8,
            fill=(255, 255, 255, 255)
        )
    except AttributeError:
        draw.rectangle(
            [logo_margin - 2, logo_margin - 2, logo_margin + logo_size + 2, logo_margin + logo_size + 2],
            fill=(255, 255, 255, 255)
        )

    # Load and process the custom logo_PEA.png
    if os.path.exists(logo_path):
        print(f"Loading custom logo from: {logo_path}")
        logo = Image.open(logo_path).convert("RGBA")
        
        # Resize logo
        try:
            # Modern Pillow method
            logo = logo.resize((logo_size, logo_size), Image.Resampling.LANCZOS)
        except AttributeError:
            # Fallback for older Pillow versions
            logo = logo.resize((logo_size, logo_size), Image.ANTIALIAS)
            
        # Paste logo in the center of the logo layer
        logo_layer.paste(logo, (logo_margin, logo_margin), logo)
    else:
        print(f"Warning: logo file not found at {logo_path}. Using fallback text.")
        # Fallback circle if logo not found
        draw.ellipse(
            [logo_margin, logo_margin, logo_margin + logo_size, logo_margin + logo_size],
            fill=(112, 6, 92, 255)
        )
        # Fallback text draw
        try:
            from PIL import ImageFont
            font = ImageFont.truetype("arialbd.ttf", int(logo_size * 0.35))
            draw.text((width // 2, height // 2), "PEA", fill=(255, 255, 255, 255), font=font, anchor="mm")
        except:
            draw.text((width // 2 - 15, height // 2 - 5), "PEA", fill=(255, 255, 255, 255))

    # Composite layers
    final_img = Image.alpha_composite(qr_img.convert("RGBA"), logo_layer)
    
    # Save as PNG
    final_img.convert("RGB").save(output_path, "PNG")
    print(f"Successfully saved custom QR Code to: {output_path}")

if __name__ == "__main__":
    output_dir = os.path.dirname(os.path.abspath(__file__))
    output_file = os.path.join(output_dir, "PEA-EVSE-001.png")
    logo_file = os.path.join(output_dir, "logo_PEA.png")
    
    generate_pea_qr("PEA-EVSE-001", output_file, logo_file)
