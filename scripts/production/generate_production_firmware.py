###############################
##   PLEASE USE FROM VSCODE  ##
###############################

import zipfile
import os
import shutil
import tempfile
import sys


def parse_flash_args(flash_args_path):
    """Parse flash_args file and extract file paths"""
    file_paths = []
    
    with open(flash_args_path, 'r') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('--'):
                continue
            
            parts = line.split()
            if len(parts) >= 2:
                file_path = parts[1]
                file_paths.append(file_path)
    
    return file_paths

def create_rar_with_custom_names(build_dir, file_paths, rar_file_path):
    """Create RAR archive with files from flash_args structure"""
    
    temp_dir = tempfile.mkdtemp()

    try:
        for file_path in file_paths:
            source_file = os.path.join(build_dir, file_path)
            
            if os.path.exists(source_file):
                temp_file_path = os.path.join(temp_dir, file_path)
                temp_file_dir = os.path.dirname(temp_file_path)
                
                if temp_file_dir and not os.path.exists(temp_file_dir):
                    os.makedirs(temp_file_dir)
                
                shutil.copy2(source_file, temp_file_path)
                print(f"Copied: {source_file} -> {temp_file_path}")
            else:
                print(f"Warning: File not found: {source_file}")

        with zipfile.ZipFile(rar_file_path, 'w', zipfile.ZIP_DEFLATED) as zipf:
            for folder_name, subfolders, files in os.walk(temp_dir):
                for file in files:
                    file_path = os.path.join(folder_name, file)
                    arcname = os.path.relpath(file_path, temp_dir)
                    zipf.write(file_path, arcname=arcname)
                    print(f"Added to archive: {arcname}")

    finally:
        shutil.rmtree(temp_dir)

def generate_compressed_production_file(build_directory, output_name):
    flash_args_path = os.path.join(build_directory, "flash_args")
    
    if not os.path.exists(flash_args_path):
        print(f"Error: flash_args file not found at {flash_args_path}")
        sys.exit(1)
    
    print(f"Reading flash_args from: {flash_args_path}")
    file_paths = parse_flash_args(flash_args_path)
    
    file_paths.append("flash_args")
    
    print("Files to include in bundle:")
    for path in file_paths:
        print(f"  - {path}")
    
    output_name_clean = output_name.replace('.bin', '')
    rar_file_name = f'{output_name_clean}_Bundle.zip'
    rar_file_path = os.path.join(f"{os.getcwd()}/scripts/production/", rar_file_name)
    
    print(f"\nCreating ZIP archive: {rar_file_path}")
    create_rar_with_custom_names(build_directory, file_paths, rar_file_path)

    print(f"\nRAR archive '{rar_file_path}' created successfully!")
    return 1

def main(project_name: str):
    print(f"Generating compressed production file: {project_name}")
    build_dir = os.path.join(os.getcwd(), "build")

    if (not generate_compressed_production_file(build_dir, project_name)):
        print("Error generating compressed production file.")
        return 1
    print(f"Compressed production file '{project_name}' generated successfully!")

    temp_dir = os.path.join(os.getcwd(), "temp_zip")
    os.makedirs(temp_dir, exist_ok=True)
    try:
        source_file = os.path.join(os.getcwd(), "scripts/production", project_name.split('.bin')[0] + "_Bundle.zip")
        print(f"Source file to copy: {source_file}")
        temp_file_path = os.path.join(temp_dir, project_name.split('.bin')[0] + "_Bundle.zip")

        if os.path.exists(source_file):
            temp_file_dir = os.path.dirname(temp_file_path)
            if temp_file_dir and not os.path.exists(temp_file_dir):
                os.makedirs(temp_file_dir)
            
            shutil.copy2(source_file, temp_file_path)
            print(f"Copied: {source_file} -> {temp_file_path}")
        else:
            print(f"Warning: File not found: {source_file}")

        modules_dir = os.path.join(os.getcwd(), "scripts/production/modules")
        if os.path.exists(modules_dir):
            shutil.copytree(modules_dir, os.path.join(temp_dir, "modules"))
            print(f"Copied modules directory to: {os.path.join(temp_dir, 'modules')}")
        else:
            print("Warning: Modules directory not found.")

        proj_name = project_name.split("-")[0]
        version = "v0.0.0"
        version_path = os.path.join(os.getcwd(), "scripts", "production", "firmware.version")
        with open(version_path, "r") as version_file:
            version = version_file.read().strip()
        print(f"Firmware version: {version}, if version is v0.0.0, please check your firmware.version under scripts/production!")
        out_dir = os.path.join(os.getcwd(), version)
        os.makedirs(out_dir, exist_ok=True)
        rar_file_path = os.path.join(out_dir, f"{proj_name}-{version}-firmware.zip")

        with zipfile.ZipFile(rar_file_path, 'w', zipfile.ZIP_DEFLATED) as zipf:
            for folder_name, subfolders, files in os.walk(temp_dir):
                for file in files:
                    file_path = os.path.join(folder_name, file)
                    arcname = os.path.relpath(file_path, temp_dir)
                    zipf.write(file_path, arcname=arcname)
                    print(f"Added to archive: {arcname}")

    except Exception as e:
        print(f"An error occurred: {e}")
    finally:
        shutil.rmtree(temp_dir)
        os.remove(source_file)


if __name__ == "__main__":
    main(sys.argv[1])
